# Prompt delivery and shared accounting

## Order at the adapter boundary

1. Preserve the provider's instruction hierarchy and native tool order.
   Render host policy, permitted tools and role guidance deterministically
   for the same capabilities. No data from repository files enters this layer.
2. When eligible, place the exact approved Repository Prefix first in the
   host-controlled **ordinary input**, separated as untrusted reference data.
   The host defines the framing. Escape delimiters. Do not inject facts into
   system or developer instructions. Leave native AGENTS.md discovery alone.
   This feature never copies AGENTS.md, even if discovery is unknown.
3. Keep varying material after the shared facts. Use existing task, checkout,
   branch, HEAD, dirty state, conversation, handoff, Team rules and settings
   fields where applicable. Keep private recall separate and include it only
   on the authorized turn. Preserve the original request, attachments and
   required envelope order, including Team rules appended by SessionHost.
   Add no Git status probe solely to lengthen a prompt.

This is an order for content FaifoCode controls. Native history, instructions,
tools and account-specific context may precede or interrupt it. On resume the
host cannot move evidence ahead of existing history. Use the current turn's
ordinary evidence position when due. Never rewrite history for a cache hit.

| Scope | Stable guidance | Varying material and limits |
| --- | --- | --- |
| Ordinary chat | Existing chat policy and authorized tools | Actual checkout and request. Private recall only in a separately approved individual chat. |
| Leader | Leader guidance and allowed coordination tools | Team settings, planning round or integration checkout, current decisions and task state. Never borrow a developer's checkout. |
| Developer | Developer tool and permission set | Assignment, lane, active task worktree, changes and handoff. Recheck on task return. |
| Reviewer | Review guidance and existing verification restrictions | Exact review target and worktree, findings and current round. No new write capability or inherited personal lessons. |

### Provider qualification

Require positive evidence for ordinary data separation, active account and
endpoint scope, authenticated local controls, safe counting, current window,
receipt correlation, revocation and history isolation. Check roles and
permissions per request. The MVP adds no agent-facing MCP tools. Lack of
tool support cannot authorize an alternate transport. Where delivery is
unsupported the owner can inspect locally. Never paste into privileged
instructions, silently change providers or request new permissions.

| Provider | Existing path and proposed boundary | Pilot status and cache evidence |
| --- | --- | --- |
| Codex | Keep `developerInstructions` on thread start and resume. Use a separate framed text item before dynamic `turn/start` input on qualified turns. Check fork and resume identity independently. | First candidate. Modern usage may include cached input. Legacy projection can lose it. No inference from a thread ID or assumed key. |
| Claude | Keep SDK query guidance and tool configuration stable. Qualify ordinary message content separately on new and resumed queries. Respect existing query lifecycle. | Local preview only. CLI controls breakpoints, TTL and writes. Count reported reads and writes separately. |
| Cursor | Retired. Preserve `provider_retired` before any work, lookup or prompt. Older conversations stay readable under existing rules. | No delivery, activation or cache probe. |
| Copilot | ACP leading host guidance, then ordinary prompt content if later qualified. Verify actual tool identity, history load and permission handling per session. | Local only. Require its own usage and destination evidence. |
| Antigravity | Same ACP placement. Recheck session configuration and compact capability. Never substitute a wider mode for a missing read-only mode. | Local only. Missing usage or reset evidence blocks delivery. |
| Grok Build | Same ACP placement. Verify session creation, loading and prompt shape on its adapter independently. | Local only. Cache accounting unknown unless explicitly reported. |

Old peers and disabled repositories retain their original requests, tool lists
and turn timing semantics for histories without prior exposure. If a peer
cannot enforce a stored exposure restriction, refuse that history before
resume. Never assume all ACP clients share capabilities.
Match exact serialized initial bytes and compatible provider, account or
endpoint, model, client version, tools, role, permissions and routing scope
before treating cache reuse as possible. Even identical inputs do not prove
a hit. Different roles can reuse a validated local rendering independently
of whether the provider can reuse any input.

## History and invalidation

For [Team context switches](team-context.md), resolve the coordinator's
intended destination first. Check the candidate history and any material
being transferred before reattachment, transcript creation or dispatch.
Do not treat the member's entire conversation as one native thread.

**Check before reuse.** Run the history check before selecting new content
and again at the final dispatch guard. It applies to every exposed window,
including a normal next turn on an already loaded thread, a disabled feature,
an empty selection or a zero budget. Keep private references to accepted
and uncertain deliveries and their source, approval and destination revisions.
Validate the entire set against the active worktree. If forgetting removed
the references, a content-free invalidation marker still blocks reuse.

When any invalid item might remain, send no request through that history.
An empty new payload or a note correcting the old fact cannot clear the
restriction. Explain the reason locally and preserve the old conversation.
Offer an owner-confirmed new context with only permitted current task data.
Do not carry the old thread ID, transcript pointer, summary, quotation or
fork. If continuity is mandatory and no safe handover is possible, keep the
turn pending for the owner. Recheck the new context independently. A clean
unexposed history remains usable with optional input omitted.

- **New agent, Team Refresh or confirmed reset.** Resolve scope again on
  the first ordinary turn. Check the leader's handover as transferred
  history, including any owner edits. Rebind developers and reviewers to
  their new contexts. A verified fresh generation starts a new ledger,
  including all carried input. No blanket memory replay. If the initial
  envelope cannot be bounded, defer until a safe reading arrives. Do not
  send a warm-up request.
- **Resume, reconnect or parked task.** Restore the destination window ledger.
  Skip an identical block known to remain present. Check source and access
  even on a skip. Do not replay a lesson because the task came back.
- **Compact.** Add nothing to the compaction request. Carry forward charges
  for anything that may survive. Revalidate against post-compact usage.
  Reinsert missing facts once only when absence is established. On uncertain
  survival keep charges and suppress repeats. If stale information might
  survive, use the invalidation rule below.
- **Source invalidation, withdrawal or scope loss.** Cancel unsent data,
  evict affected renderings and mark earlier deliveries invalid. Apply the
  history check even when HEAD has not moved. Never force compact.
- **Switch, handoff, fork or lost history.** Check destination consent,
  principal, checkout, model, tool set and actual native history before
  sending even a transcript pointer. Use the [transfer rules](context.md).
  A clean destination resolves facts anew. Private records require a new
  owner action. Never inherit a grant from a source thread, including on
  switch back. Block unsafe transfer, explain why and offer a clean start.
  A missing mandatory briefing on ACP fallback cannot be repaired with
  repository data. Preserve ordinary fallback with optional injection off.

## One budget

Use conservative token bounds after provider serialization. These are pilot
limits, independent of billing and the user's economic compact setting.
Cached tokens occupy context. Never lower a reservation because input might
be cached.

| Quantity | Count exactly once |
| --- | --- |
| W | Verified usable context capacity for this model and thread, limited by a known smaller effective threshold when applicable. |
| U | Latest valid occupied tokens for that window, plus a safe upper bound for accepted input, tool traffic and generation since that observation. |
| P | Pending required input unseen by U, including instructions, native overhead, tools, user text, images, attachments, current rules and handoff. |
| R | Reserved reply and ordinary tool capacity, at least the configured safe output and tool bounds. If those bounds cannot be established, omit optional data. |
| Q | Outstanding optional reservations absent from U and P, including uncertain sends. |
| M, T | Optional tokens charged or reserved in this window and this turn respectively, including Q, earlier accepted additions, schemas, requests, results, framing and repeated bytes. |

A trusted counter or proven upper bound is required for every component.
For a provably empty new window only, a verified empty history and bounded
native bootstrap in P can establish U = 0. An empty local thread ID alone
is insufficient. Missing, stale, negative, contradictory or wrong-generation
usage otherwise disables all model-facing additions. Recheck before every
result and after every change to the envelope. Missing billing or cache
fields alone leave that metric unknown.

**Codex qualification.** A model catalog value, earlier thread, sample
request or constant safety percentage cannot establish the effective window
or bootstrap size. Until both bounds are available, the first eligible
operation is local preview only. Send ordinary required input on a clean
thread without a paid probe. Re-evaluate on the next ordinary turn if a
current reading becomes available. An explicit selection expires with its
turn. Ask for a new selection before sharing it later.

**Usage reconciliation.** For verified Codex events use the latest valid
`last.totalTokens` as an occupancy observation with the matching
`modelContextWindow` and add uncovered work as required for U. For per-turn
usage take the difference between accepted final `total` counters and the
preceding boundary of the same native window. Use a zero baseline only for
verified new counters. Never sum cumulative snapshots. Deduplicate repeated
events. For a missing boundary, unexplained reset, counter regression or
uncertain attribution, flag the affected metric unavailable. Preserve
outstanding reservations. Count cached input once within inclusive input.
Use the [Luna observations](../luna-spike.md) as arithmetic fixtures.

    occupied = U + P + Q
    free = max(0, min(W - R, floor(0.90 * W)) - occupied)
    window_left = max(0, min(4000, floor(0.05 * W)) - M)
    turn_left = max(0, 2000 - T)
    available = min(free, window_left, turn_left)

M and T are independent caps. Never subtract them again from free. Track
the coverage of each usage sample and reconcile Q into U on acknowledgement
without charging it twice. Use integer comparisons before rounding.

1. Reserve required material and R first. At or above 90% occupancy add
   nothing. From 80% to below 90% allow only owner-requested recall.
2. Within available capacity allocate explicit actions first, at most 500
   tokens per complete exchange. Next admit one intact prefix up to 800
   tokens when due. Place it before recall on the wire. Recompute after
   each allocation. Drop duplicates before charging.
3. Automatic selection runs only in the experimental harness. Apply the
   following further ceiling to **total** automatic tokens this turn, using
   occupancy immediately before the next candidate. Subtract prior automatic
   reservations this turn. Omit any item that cannot fit intact.

| Occupied share of W | Automatic ceiling |
| --- | ---: |
| Below 30% | 2,000 |
| 30% to below 60% | 1,000 |
| 60% to below 80% | 500 |
| 80% or more | 0 |

Never omit a required tool, trim the user's text or trigger compact to make
space. If required input alone is too large, preserve the existing provider
error or recovery path. Additional optional tool definitions, if ever enabled,
must reserve their complete bounded call and result before advertisement.
Ordinary tool results use their reserved allowance, then update occupancy
before more optional work. No paid helper model.

**Worked case.** W = 32,000, U = 18,000, P = 2,000, R = 4,000,
Q = 0, M = 1,300 and T = 0. Occupancy is 62.5%, free is 8,000 and the
window has 300 optional tokens left. A selected 180-token summary fits.
A 160-token prefix then fails the remaining 120-token cap. If the summary
is merely reserved, Q becomes 180 and M becomes 1,480. Acceptance moves
those 180 into U with no change to M. At 25,600 occupied only explicit
recall remains. At 28,800 none remains.

**Atomicity.** Key the window by principal, machine, repository, destination
account, adapter, model, native thread and verified window generation.
A change of label alone cannot reset charges for a continuing physical
window. Attach turn ID, attempt ID, item kind, version, digest, scope and
permission revisions to each durable reservation. Serialize allocation for
that window. Reserve before dispatch, commit once on acceptance, release on
definite rejection before delivery and hold unknown outcomes across restart,
cancellation or timeout. Reconcile before retry. A duplicate acknowledgement
is idempotent. An actual resend needs a new reservation. Preserve conservative
charges across compact and history transfers until absence is proven.

## Redacted request examples

Synthetic ordinary chat, one verified new window. Labels show boundaries,
not literal provider syntax. No native repository instructions are copied.
The same user bytes and host role apply to each case.

**Baseline**

    Host      chat policy v3 | tools read, search
    Current   repo R | worktree W1 | branch fix-a | HEAD A | clean
    User      Which target tests Queue::finish? Check the flaky wait.

**Prefix and an explicitly selected private summary**

    Host      chat policy v3 | tools read, search
    Repo      [reference data v1]
              module Queue = src/queue
              test Queue = queue_tests
              reference = docs/testing.md#queue
              [/reference data]
    Current   repo R | worktree W1 | branch fix-a | HEAD A | clean
    Private   [evidence] Queue::finish signals completion before idle.
              Source tests/queue_test.cpp, completion case. [/evidence]
    User      Which target tests Queue::finish? Check the flaky wait.

**After an unstaged edit of the selected testing document and test source**

    Host      chat policy v3 | tools read, search
    Current   repo R | worktree W1 | branch fix-a | HEAD A | dirty
    User      Which target tests Queue::finish? Check the flaky wait.

The owner sees two stale-source reasons locally. The clean context carries
neither old target nor lesson. An approved refresh can substitute
`queue_unit_tests` in the next eligible prefix. The private lesson stays
suspended until separately confirmed. A second eligible worktree still on
the old approved sources keeps its own valid rendering.
