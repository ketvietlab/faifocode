# ADR: A team leader hands over to a new context when the user asks or compaction is not enough

Status: accepted (2026-12-29). Amends ADR 2026-11-25 (batched delivery, decision 1) and
ADR 2026-12-28 (team refresh, §3).

## Context

The leader is never reset automatically, because it holds what no board does: what the user
wants, why something was decided, what is half done. Over a long-running team its context
grows until compaction no longer brings it down, also across a team refresh.

## Decision

A user can have the leader hand over: from the leader's menu in the sidebar, or with a team
refresh, which asks for it in the same transaction as the new round. A team can also set a
handover limit, which asks for it after a compaction that was not enough (below). Nothing else
does: the automatic resets of developers and reviewers still never apply to the leader.

1. The daemon records the request in the team document (`leader_handover`) with its source
   (`user` or `team_refresh`), through one function for every source. A refused or
   failed refresh records none. A second request while one is under way is refused
   (`handover_pending`), as is one for a leader with no native context (`no_context`).
2. When the leader is idle and waits for no answer, the daemon opens a turn on the **old**
   context that asks for a note: the user's goals and constraints, decisions and why,
   half-done work, who and what is waited on, the next step. The leader writes it with
   `team_leader_handover`, a tool only that leader has and only for a pending request. The
   note is cut at 16 KiB, between characters.
3. While that turn runs, the conversation takes no steer, agent message or wake; they stay
   queued for the new context.
4. When the turn ends well and a note exists, the daemon removes the native thread, sets a
   context floor and records `session.context_reset` (reason `leader_handover`). The next
   turn starts a new thread that opens with the note and a short board briefing. No
   transcript is written. The record is removed once a provider accepted that turn.
5. A turn that fails, is stopped by the user or writes no note keeps the old context. The
   state becomes `failed` with a reason, and the user may ask again.

The chat, conversation number, name, settings and schedules do not change. Deleting old
history stays a developer and reviewer choice.

### States and restart

`requested` → `writing` → `ready` → `deliver` → removed, or `failed`. All are stored, so a
restart finds them. A `writing` turn whose end is in the journal counts as it ended, so a
failed or stopped turn keeps the old context even with a note. One the restart cut short
becomes `ready` with a note and is asked again without one. `ready` removes the thread once,
in one transaction with the move to `deliver`. A step that cannot be stored is stored again
while the engine runs.

### After compaction: the handover limit

A team's `leader_handover_tokens` is 0 (Off) or 50,000 to 1,000,000, and below
`leader_compact_tokens` when both are on; `team.create` and `team.update` refuse anything else,
also when only one of the two changes. A team made from the New team form starts with 75,000.
An existing team, and a client that sends nothing, have Off.

The limit is looked at only after the leader's context was compacted, whatever compacted it: the
team's context limit, the conversation's or provider's Auto-compact, or the user. A context that
merely reaches the limit is left alone.

1. A confirmed compaction (`item.completed` of a `contextCompaction` that neither failed nor was
   interrupted) is recorded in the team document (`leader_compaction`), in the leader's thread.
   Codex may tell it by its `context_compacted` marker alone; a marker and an item of one turn
   are one compaction.
2. The first context size measured after it decides. At or below the limit, the record is
   removed and the compacted context goes on. Above it, the size is stored with the record. A
   size measured before the compaction, or an estimate, is never used. Claude's sidecar reads
   the size on its own time, so it marks the reading of a probe started after the compaction
   (`after_compaction`) and sends it even when the size did not change; only that one decides.
3. Once the leader is idle, waits for no answer, and the team is neither planning, paused nor
   quiesced, the daemon records the handover with source `compaction` and removes the record in
   one transaction. So one compaction leads to at most one handover, also across restarts. A
   changed thread drops it instead. Changing the limit drops the record at once, so a new limit
   applies from the next compaction.
   A handover asked for in any other way clears the record too, and a compaction while one is
   under way records nothing: no second handover is queued behind it.
4. From there the handover is the one above. A failed one keeps the compacted context and says
   why; the next compaction may ask again, and the user may ask at any time.

The first measurement comes from Codex and Claude. Cursor, Copilot, Grok and Antigravity report
no confirmed compaction, so the limit does nothing for a leader on them.

### Clients

`team.leader_handover` `{team_id}`, feature `teams.leader_handover/1`, on the local
connection only. Teams carry `leader_handover` with `state`, `error` and `turn`, never the
note. A refresh sent from a paired device asks for the handover too; the
`teams.refresh/1` messages do not change.

Feature `teams.leader_handover_limit/1` says the engine takes `leader_handover_tokens` in
`team.create` and `team.update`; a team carries it. The desktop offers it on the New team
form and in the team's context settings, and not to an engine without it.

## Consequences

- A handover costs one turn on the old context, which may be large.
- What the leader leaves out of the note is gone from its context. The chat stays readable
  to the user, and the board, rounds and task history stay readable to the leader.
