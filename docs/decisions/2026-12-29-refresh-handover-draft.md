# ADR: The user reads the leader's handover before a team refresh

Status: accepted (2026-12-29). Extends [the leader's handover](2026-12-29-leader-context-handover.md)
and [team refresh](2026-12-28-team-refresh.md).

## Context

A refresh asks the leader to hand over only after the round is closed, and nobody reads the
note before the old context is gone.

## Decision

A client can have the leader write a **handover draft** first. The user reads and edits it,
and the refresh uses exactly that text. Until the refresh nothing changes on the board, in
the rounds or in any member's context. It is the same record (`leader_handover`) and the same
reset as the leader's handover, not a second one.

The leader's menu (`team.leader_handover`) is unchanged and has no reading step.

### 1. Feature and commands (`teams.refresh_handover/1`)

Listed like `teams.refresh/1`: to local clients, on peer links and in the capabilities the
engine reports to the hosted service. A client without it keeps the earlier refresh flow. A
paired device also needs `teams.remote/1` and `teams.refresh/1`.

`team_id` is a string, as in every team command.

| Command | Payload | Result |
| --- | --- | --- |
| `team.refresh_handover.prepare` | `team_id`, `expected_revision`; `expires_at` from a paired device | `{ok, team, draft}` |
| `team.refresh_handover.get` | `team_id` | `{ok, draft, note, written_note, board, leader_context_tokens?}` |
| `team.refresh_handover.save` | `team_id`, `draft_id`, `revision`, `note`; `expires_at` from a paired device | `{ok, team, draft}` |
| `team.refresh_handover.discard` | `team_id`, `draft_id`; `expires_at` from a paired device | `{ok, team}` |
| `team.refresh` | adds optional `handover: {draft_id, revision}` | unchanged |

`get` is a read (`teams.read`); the others are writes (`teams.write`). `expires_at` follows the
rule of `team.refresh`. A command id of `prepare`, `save`, `discard` or `refresh` that already
ran returns its first result for 7 days, as for `teams.refresh/1`, also after an engine restart.
A `save` sent again therefore never replaces newer text. An engine that stops between storing a
text and storing that result answers the repeat with `stale_draft`, which changes nothing
either.

`draft` is `{draft_id, state, revision, started_at, written_by, edited, error_code?, error?}`.

- `state`: `requested`, `writing`, `drafted`, `failed`. A client treats an unknown one as
  `writing`.
- `revision` is a whole number that rises with each change of the text.
- `written_by`: `leader`, `user` or `none`. `edited` is true when `note` differs from
  `written_note`, which is what "Undo my edits" saves again.
- `note` and `written_note` are plain text, at most 16 KiB of UTF-8 each. A line that starts
  with `- ` is a list item, another non-empty line is a heading.
- `board` is what the engine would add now: `{tasks: [{id, title, state, owner}],
  decisions: [{id, title}], tasks_total, decisions_total}`, at most 40 rows each. It is read
  again at the refresh and cannot be edited. A task title or a decision question is cut to 200
  characters and an owner name to 80, so the largest `get` answer stays under the 384 KiB of
  plaintext of ADR 0116 §6. A `save` of a full note stays under 64 KiB sealed.

The text of a draft is only in the answer of `get`. It is not in `save`'s answer, in the team
document a client receives, in `team.changed`, in session metadata or in an event. A client
reads it again when `draft.revision` changes.

**Where the state is.** A team carries `leader_handover` with `source: "refresh_draft"` and the
fields of `draft`. The summary a paired device reads carries the same object as
`refresh_handover`; it is absent when there is no draft. `team.get` also answers it in the
`unchanged` form.

### 2. States

| From | Event | To |
| --- | --- | --- |
| none | `prepare` | `requested` |
| none | `prepare`, the leader has no context | `failed` (`no_context`) |
| `requested` | the leader's turn starts | `writing` |
| `writing` | the turn ends well with a note | `drafted` |
| `writing` | the turn fails, is stopped, or writes no note | `failed` |
| `failed` | `prepare` | `requested`, a new `draft_id` |
| `failed` | `save` (also with an empty note) | `drafted` |
| `drafted` | `save` | `drafted`, `revision` rises |
| `drafted` | `team.refresh` | the refresh runs; the note opens the leader's new context |
| any | `discard` | none; a running turn of the draft is stopped |

"Write it myself" saves the user's text; "Use the board only" saves an empty note. A client
saves while the user types, so that closing it loses nothing.

`failed` has `error_code` `no_context`, `turn_failed`, `turn_stopped` or `no_note`, and
`error`, a sentence to show (a provider's usage limit is `turn_failed` with its message). A
client treats an unknown code as `turn_failed`.

### 3. The team is held

While a draft exists, in any state, the team starts no turn except the leader's writing turn.
Messages, digests, background job results and `team_wait` wakes stay queued and are delivered
after the refresh or the discard. A turn or steer a client sends to a member is refused with
`handover_draft_held`. The team page says the team is held and reopens the draft. Paused teams
can prepare a draft.

A draft ends only with a refresh, a discard, or the deletion of the team or its leader.

The writing turn may compact its own context. An automatic handover (a compaction threshold that
asks the leader to hand over) neither creates nor replaces a request while the team has a
`leader_handover` record, a `drafted` or `failed` draft included.

### 4. Refresh

`prepare` is refused by the same blockers as a refresh (`team_busy`).

With a draft in `drafted`:

- The queued messages the hold itself kept do not block (`messages_pending` is not reported).
- `expected_revision` may also be an earlier revision, if every change since was a change of
  the draft. Other changes still answer `stale_team`.
- In one transaction the round closes, the note and the board rows are stored with it, the
  leader's native thread is removed with a context floor, and the record moves to `deliver`.
  The leader is not asked to write again.
- With `handover`, both `draft_id` and `revision` must match, else `stale_draft`. Without it
  (an older client) the draft is used as it is.

With a draft in `requested` or `writing`, a refresh is refused: `team_busy` with a blocker
`{"kind": "handover_writing", "session_id": <leader>}`. With a `failed` draft and no
`handover`, the refresh behaves as without a draft: the leader hands over after it. With
`handover` naming a draft that is not `drafted`, it answers `stale_draft` or
`draft_not_found`.

A refresh without any draft behaves as before.

### 5. Rounds and chat

- `team.round.get` answers `handover: {note, written_by, edited, board}` beside `round` when
  one was stored, on every section; the `round` object of `team.rounds.list` has
  `has_handover`. A refresh of an older client stores the note when the leader's handover
  completes. A client shows nothing when the field is absent.
- The leader's `session.context_reset` event (reason `leader_handover`) has `round` when the
  handover belongs to a refresh. A client draws the round's line there and reads the card with
  `team.round.get`.

### 6. Restart

All states are stored. `writing` is judged as in the leader's handover: a turn whose end is in
the journal counts as it ended; one cut short becomes `drafted` with a note and is asked again
without one. `drafted` and `failed` stay as they are, with the user's edits. The refresh is one
transaction, so a round is never closed twice.

### 7. Refusals

| `error_code` | When | Client |
| --- | --- | --- |
| `team_not_found` | no such team | close |
| `invalid_payload` | a field is missing or wrong | show |
| `stale_team` | `expected_revision` is behind (carries `team`) | reload, ask again |
| `team_busy` | `prepare` or `refresh` while busy (carries `team`, `blockers`) | show blockers |
| `handover_pending` | `prepare` while a draft is `requested`, `writing` or `drafted`, or while another handover is under way, or before the leader received the note of the last refresh; `team.leader_handover` while a draft exists | read the team. With `refresh_handover`, open the draft. Without it the leader is handing over by itself (its menu, or an automatic threshold): there is no draft to open, say so and wait |
| `draft_not_found` | no draft with this id | reload |
| `stale_draft` | `revision` or `draft_id` is behind | keep what the user is typing, say the draft changed elsewhere, read it with `get` and let the user choose which text to keep; never overwrite or drop either by itself |
| `draft_writing` | `save` while `requested` or `writing` | wait or discard |
| `note_too_large` | `note` over 16 KiB of UTF-8 | shorten |
| `handover_draft_held` | a turn or steer to a member of a held team | keep the text, open the draft |
| `request_expired` | past `expires_at` | ask again |
| `team_scope_forbidden`, `unknown_operation`, `teams_unavailable` | as for every team command | |

A client shows `error_message` for a code it does not know. The message of
`handover_draft_held` stands on its own, for a client that does not know the draft: "This team is on hold until its leader's handover is read. Refresh the team or discard the handover to continue."

### 8. Protection on the way to a paired device

A draft can hold what was said in the chat. The commands are team commands of
[ADR 0116](0116-teams-on-paired-devices.md): payload sealed to the machine, result sealed to
the device that asked. The hosted service sees the command kind, the capability and the result
code, never a note, a board row or an error sentence. The note must not be put into any field
that travels readable, and no new readable field is added. The stored round follows the same
rule, as `team.round.get` is sealed. The hosted service has to accept the four new kinds.

`tests/daemon/fixtures/team-refresh-handover-v1.json` holds the JSON every client shares.

## Consequences

- A draft costs one turn on the old context, also when the user then discards it.
- A forgotten draft stops the team's work, so every client shows that the team is held.
