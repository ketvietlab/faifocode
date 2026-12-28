# 0139: Compact a resting conversation before its prompt cache expires

Status: accepted
Date: 2026-12-06

The user can also ask for a compaction:
[2026-12-21](2026-12-21-manual-compaction.md) adds the source `"manual"` to the ones below.

## Context

A provider's prompt cache keeps the processed prefix of a conversation for a limited time.
When a long conversation rests past that lifetime, the next message rewrites the whole history
into a cold cache at the full input price. Claude Code avoids this with idle compaction: shortly
before the cache expires it summarises the conversation while the cache is still warm, and the
next message starts from the much smaller summary.

FaifoCode cannot rely on the provider runtimes to do this. The Claude sidecar closes its SDK query
at the end of every turn, so the runtime's own idle timer never fires, and Codex has no idle
compaction. ADR 0021 left native compaction timing to the providers and ruled out an extra
compaction request; this ADR amends that for the one case below.

Team developers can start a fresh native context when their team wakes them (ADR 0114 §11).
Reviewers keep a separate context per task and can return to it in later review rounds.

## Agent Team compaction after a turn

The daemon requests explicit compaction after a successful Codex or Claude turn that reports
more tokens of current context in that turn than the team allows the member's role. It applies
to team leaders and to reviewers still using the native context of an unfinished task. Exactly
the limit, missing usage, failed or interrupted turns, and turns that already compacted do not
qualify. Developer reset rules and conversations outside a team keep their existing behavior.

Amended 2026-12-23: the limit is a team setting for each role, `leader_compact_tokens` and
`reviewer_compact_tokens` ([ADR 0114 §11](0114-agent-teams.md)); it was 150,000 for both. 0 is
Native: the daemon never compacts after a turn, and only the conversation's own auto-compaction
bounds its context. A new team gives its leader 150,000 and its reviewers Native; a team saved
before the settings keeps 150,000 for both. The daemon reads the limit when a turn ends and once
more just before it compacts, so a change counts for a turn that is still running and never
stops it.

Amended 2026-12-29: while the team is planning, the leader's limit counts as 0 (Native), both
when its turn ends and at the check just before compacting (ADR 0114 §11). Cache-expiry
compaction of an idle conversation is unchanged.

The daemon considers this after completion handling and gives pending messages and wakes
priority. It discards the request if the conversation or review context has changed, the
conversation is busy, awaiting a user reply or archived, or the user stops it. This one-shot request is held only
in memory. The same explicit provider calls and quiet turn semantics as idle compaction
apply, with `compaction: "post_turn"` identifying the source in the journal.
For a leader with a Git integration checkout, the request can wait once for checkout
preparation. When the checkout settles, waiting messages get the first opportunity to start.
Compaction then rechecks the original turn, thread and context, and drops the request if any
of them changed. Each eligible candidate that is skipped logs one
`post_turn_compaction_skipped` reason without conversation data.
The usage popover of a team leader's or reviewer's Codex or Claude conversation names this
compaction with the team's limit ("Compacts after a turn that ends above 150K tokens", for a
reviewer "after a review turn") instead of leaving it to the provider. With Native it does not.
A developer's names the limit at which the team's next message starts a new context, on any
provider that reports its context size. Where a limit applies, the popover's figure, percentage and bar and
the composer's ring are measured against the smaller of the limit and the provider's window, with
the window named below when it differs. Above the limit the figure passes 100% while the bar and
ring stay full. A reviewer above the limit with no unfinished review task is told that the turn
ends without compacting. For a daemon without the settings the desktop names the
150,000 it compacts leaders and reviewers at.

Known limit: under `context_reset: never` a developer's limit takes no effect, and a reviewer's
seldom does. The daemon then starts no new context for size, and it returns before it ties a
reviewer's context to the task under review, so a review turn does not qualify for compaction.
The exceptions are a context tied before the team changed to `never`, and one begun when the
reviewer moved from a planning review to a task: `reviewer_compact_tokens` still applies to these
until that task is done. The team's read model names that task in the reviewer's
`unfinished_review_task`, by the rule the compaction itself uses, and under `never` the popover
names the reviewer's limit only while the field is there. A daemon without the field leaves the
desktop no way to tell, so the popover then leaves the limit out.

Provider-native auto-compaction and its configured limits (ADR 0021) continue to apply.
The `idle_compaction` setting controls only the timer based on prompt cache lifetime.

## Decision

The daemon schedules the compaction (`runtime/IdleCompaction` holds the policy,
`SessionHostIdleCompaction.cpp` the timer and the turn).

### When

At the end of every turn the daemon computes when the conversation compacts:

| Provider | Cache lifetime | Compacts after the turn ends |
| --- | --- | --- |
| Claude | the lifetime its last request wrote: 1 hour (`ephemeral_1h_input_tokens`) | 54 minutes |
| Claude | 5 minutes, or not reported | never |
| Codex | not reported; OpenAI documents at least 30 minutes | 27 minutes (estimated) |
| Cursor, Copilot and others | unknown | never |

The time is 90% of the lifetime. Nothing is scheduled when:

- the conversation is a team developer, or a reviewer whose current native context has no
  unfinished task. Completed tasks, parked contexts and planning-only contexts are excluded;
- the turn that just ended was itself an idle compaction;
- idle compaction is turned off.

When the time comes, the daemon compacts only if all of these hold, and otherwise logs why and
waits for the next turn to end:

- The conversation is idle: no turn starting or running, state `ready`, not archived, no live
  background task, and no pending handoff or context reset note.
- It has a native thread.
- A reviewer is still on the unfinished task that was current when the timer was scheduled.
- Its last reported context is at least 200,000 tokens. Smaller contexts cost less to resend
  than to summarise.
- The timer is at most 60 seconds late. A computer that slept through the time finds the cache
  already gone, and compacting then saves nothing.

### How

The compaction is an ordinary turn with `agent_origin.compaction = "idle"`. The journal records
its `user.message` with display text "Compacting the context before the prompt cache expires"
and `compaction: "idle"`; its `turn.completed` or `runtime.error` carries the same field.

- Claude: the sidecar sends `/compact` with `compact: true`. It accepts the SDK's
  `compact_boundary` and successful `compact_result` as the turn's result, and fails the turn on
  a failed `compact_result`. Every `turn.completed` from the sidecar now carries `cache_ttl`
  (`1h` or `5m`) when the turn's requests wrote a cache.
- Codex: the daemon calls `thread/compact/start {threadId}`, which runs as a turn on the app
  server.

The compaction adds no worktree note, agent guidance or context note to the turn. A
conversation whose transcript was read before the compaction stays read after it. The
compaction does not set awaiting reply, does not change the work report, and raises no phone
notification (`PushSignals` skips events whose payload has `compaction`). Steering is refused
with `session_busy` while it runs. A failed compaction leaves the conversation `ready`.

A team leader's ADR 0114 §11 `cache_cold` reset counts its idle time from the end of its last
turn, which is now the compaction, and its context is then small, so it usually keeps the
compacted thread.

### The setting

The choice belongs to the daemon and is on by default. The journal keeps it in `agent_options`
(one row: `idle_compaction`, `revision`). Local IPC adds:

- `agent.options.read` → `{ok, revision, options: {idle_compaction}}`
- `agent.options.apply {options: {idle_compaction}, expected_revision}` → the same, with errors
  `invalid_options`, `options_conflict` and `journal_error`.

Both are listed in the local `daemon.hello` capabilities. Control v2 refuses them as
`unknown_operation`; a phone cannot change the setting. Turning it off clears every scheduled
compaction; turning it on schedules each conversation at the end of its next turn.

Desktop shows the choice under Settings → Providers ("Context while away") and maps
`daemon/agentOptions/<read|apply>` to these operations when the daemon advertises them.

## Consequences

- A long conversation that rests for most of an hour resumes from a summary in a warm cache
  instead of resending its whole history at full price. The summary loses detail, as manual
  `/compact` does.
- Codex timing is an estimate. If its cache expired sooner, the compaction pays for a cold
  read once, at most once per rest.
- The daemon does not journal the cache lifetime, so a daemon restart forgets every scheduled
  compaction until each conversation's next turn ends.
- Mobile clients show the compaction's `user.message` text like a user message until they
  recognise `compaction`; Desktop shows it as an "Idle compaction" notice.
- Tests: `faifocode_idle_compaction_tests` (policy and the scripted fake providers on a fake
  clock), `tests/daemon/claude-sidecar/idle-compaction.test.mjs`, and the push-signal and
  Settings widget tests. None uses a provider account.
