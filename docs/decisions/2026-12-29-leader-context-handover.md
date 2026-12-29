# ADR: A team leader hands over to a new context when the user asks

Status: accepted (2026-12-29). Amends ADR 2026-11-25 (batched delivery, decision 1) and
ADR 2026-12-28 (team refresh, §3).

## Context

The leader is never reset automatically, because it holds what no board does: what the user
wants, why something was decided, what is half done. Over a long-running team its context
grows until compaction no longer brings it down, also across a team refresh.

## Decision

A user can have the leader hand over: from the leader's menu in the sidebar, or with a team
refresh, which asks for it in the same transaction as the new round. Nothing else does;
automatic resets still never apply to the leader.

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

### Clients

`team.leader_handover` `{team_id}`, feature `teams.leader_handover/1`, on the local
connection only. Teams carry `leader_handover` with `state`, `error` and `turn`, never the
note. A refresh sent from a paired device asks for the handover too; the
`teams.refresh/1` messages do not change.

## Consequences

- A handover costs one turn on the old context, which may be large.
- What the leader leaves out of the note is gone from its context. The chat stays readable
  to the user, and the board, rounds and task history stay readable to the leader.
