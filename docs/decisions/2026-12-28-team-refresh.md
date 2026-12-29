# ADR: Refresh a team — archive finished work and give members new contexts

Status: accepted (2026-12-28). Extends ADR 0114, 0115, 0116 and 0142.

## Context

A team that runs for long fills its one JSON document with finished tasks, and its
developers and reviewers carry context and chat history they no longer need. The owner
wants to keep the team and clear the desk. The leader keeps its context.

Amended 2026-12-29: a refresh also asks the leader to hand over to a new context
([decision](2026-12-29-leader-context-handover.md)). Where this ADR says the leader keeps
its context, that holds until the handover completes, and when it fails.

## Decision

### 1. What stays and what moves

A refresh closes a **round** (1, 2, …). It keeps the team, its number, members,
conversation numbers, roles, names, lanes, settings, providers, schedules, goal, plan,
planning rounds, and the `T-n` / `D-n` counters, which are never reused.

| Item | Stays on the board when | Otherwise |
| --- | --- | --- |
| Task not done | always | |
| Done task | its worktree folder still exists (never the main checkout); or a workplace of it is still to be cleaned (below); or an open decision names it; or an approved Spec Kit round that links it is not yet `verified` (an OpenSpec change also until it is archived); or a task that is not done depends on it | moves to the round |
| Decision, open | always | |
| Decision, answered or withdrawn | it names a task that stays (merge offers, review passes and "asked once" rules read it) | moves to the round |
| Team Updates | | all up to the refresh belong to the round |

**Workplaces.** A task's `workplaces` are the only record of which folders, also on other
machines, are still to be cleaned. A done task therefore stays (reason `worktree`) while it
has a workplace that is neither removed nor recorded cleaned, except:

- a `log` on this computer: it is kept for 14 days and must not hold the task;
- a place reported as `shared`: nobody is meant to remove it, so it would hold the task for
  ever.

A `log` on another machine holds the task like any other place there, because only the
leader can record it cleaned. Archived tasks keep protecting what they reported as shared
from another task's cleanup, and `team_task_cleanup` still removes an archived task's logs
once their 14 days have passed, writing the outcome back into the round. The days count from
the verified merge, or for a task closed without one, from the refresh.

**Archived tasks stay readable.** The leader keeps its context and will ask about them:
`team_tasks task_id=<id>` answers from the round, with `archived_round` and marked read
only. Every command or tool that would change such a task, apart from that cleanup, refuses
with `task_archived` and names the round, never `task_not_found`.

A done task that an unfinished task depends on stays (reason `dependency`), so the daemon's
dependency rules never look outside the board. A later `depends_on` that names a moved id is
refused with `task_archived`. After a refresh an empty board is not a stall: the watchdog does
not wake the leader for it.

### 2. Storage

New tables, created with `IF NOT EXISTS`; the journal format number does not change.

- `team_rounds(team_id, round, closed_at, actor, team_revision, updates_through,
  tasks, decisions, history_deleted)`
- `team_round_items(team_id, round, kind, number, item_id, document, places_left)`, one row
  per task or decision, the document being its JSON as it was. `places_left` marks the few
  tasks that still have a local log or a shared place, so cleanup reads only those.
- `team_history_purge(session_id, generation, through_cursor, boundary_at,
  provider_targets)` and `session_history_floor` (§6), only for a refresh that deletes
  history. `started_at` of a round is the previous round's end, or the team's creation.

Team Updates rows do not move. The team page and `team.updates.list` show rows above the
last `updates_through`; the daemon's own rules still see all of them.

The round number, the archived task ids and the Updates floor are read from these tables,
not from the team document, so an older daemon that rewrites the document cannot lose
them.

One transaction holds: the round and its items, the shorter team document, the member
contexts (current and parked, removed), the cleared native thread of each developer and
reviewer, the pending "new round" notes and the purge rows. A stop at any point leaves all
of it or none.

`team_history_texts` stays as it is (task ids are unique for the life of a team). Deleting
the team deletes its rounds; purge rows outlive it.

### 3. Member contexts

- Developer and reviewer: the next turn starts a new native thread. No handoff transcript
  is written or named, a pending handoff or reset note is dropped, and parked contexts are
  forgotten. The old thread ids stay listed on the conversation for scoped deletion. The
  turn begins with a short note: the team started a new round; read `team_get`. A
  `session.context_reset` event with reason `team_refresh` marks the point.
- Each refresh, with or without `delete_history`, records in its transaction a context floor per
  member (`session_context_floor`: last event cursor and provider). Every transcript written
  later (provider change, context reset, worktree change) starts after it, so kept history
  stays readable to the user and never reaches a provider again. A floor that cannot be read
  yields an empty transcript; when nothing was said after the floor, no transcript is written or
  named.
- Leader: thread, context and history are untouched. Its next turn carries one short note
  that the board moved to a new round.
- Waits set with `team_wait` are cancelled.

### 4. When it is refused

`team_busy` with `blockers` `[{kind, task_id?, session_id?}]`, and nothing changes. A
client must tolerate a `kind` it does not know.

| `kind` | When |
| --- | --- |
| `task_in_progress`, `task_in_review` | a task is in that state |
| `member_running` | a member's turn runs or is starting |
| `member_waiting_approval` | a member waits for an approval or an answer |
| `background_job` | a member owns a background job that has not ended |
| `messages_pending` | the team has a held or unsent message, or one queued for a member |
| `plan_merging` | a plan is being merged, or a plan pull request is open |
| `worktree_cleanup` | a worktree of the team is being removed |
| `history_deletion_running` | the local history of an earlier refresh is still draining (a provider thread that cannot be deleted yet does not block) |

A paused team can be refreshed, unless it holds messages. Unread actionable Updates do not
block: they move to the round and the leader's note says so.

### 5. Protocol (`teams.refresh/1`)

The name is listed to local clients, on peer links and in the capabilities the daemon
reports to the hosted service; a client hides the feature without it.

**`team.refresh`** `{team_id, expected_revision, delete_history?, confirmation?,
expires_at?}` → `{ok, team, round, archived_tasks: <count>,
refreshed_members: [session_id]}`; `round` is the round just closed.

- `expected_revision` is the revision of the whole team and must be equal, else
  `stale_team` with the current team. The user confirms only what they saw.
- A paired device must send `expires_at` (RFC 3339, UTC), at most 10 minutes ahead (2
  minutes of clock difference are tolerated). Past it, `request_expired`; missing or too far
  ahead, `invalid_payload`. A command can wait long for a machine that is offline.
- A command id that already ran returns its first result, also after a restart and after
  `expires_at`: the result is stored in the refresh's own transaction and kept for the
  journal's command-result retention (7 days).
- `expires_at` is checked when the command **executes**, in or just before the refresh
  transaction, not only when it arrives: nothing runs after `expires_at` plus the 2
  minutes. A hosted service may deliver the same command id again: a command that ran
  answers with its first result, one that did not answers `request_expired`.
- From a paired device, `delete_history` needs `confirmation` exactly `"DELETE"` (a
  constant, never translated), else `confirmation_required`. It needs the team write
  capability, as `team.delete` does.
- A refusal to a paired device keeps `error_code` and `error_message`. `team_busy` and
  `stale_team` also carry `team`, in the summary form a paired device reads; other codes may
  not. `blockers` comes with `team_busy` and no other code.
- A refresh publishes the team change as any other, so boards, the home tree and the
  waiting count reload. Archived decisions are closed and count nowhere.

**`team.get`** answers with `refresh` beside `team`, also in the `unchanged` answer to
`known_revision`, because a team becomes busy or idle without a new revision:

```json
{"round": 1, "available": false,
 "blockers": [{"kind": "member_running", "session_id": "..."}],
 "archive": {"tasks": 12, "decisions": 4},
 "stay": {"tasks": [{"id": "T-13", "reason": "open"}], "tasks_total": 1, "decisions": 0},
 "fresh_members": {"developers": 3, "reviewers": 1},
 "history_deletion": {"sessions_total": 1,
                      "sessions": [{"session_id": "...", "reason": "provider"}]}}
```

`round` counts the closed rounds (0: there is no past round), also in the `unchanged`
answer; a client shows past rounds from it. `available` is false exactly when `blockers` is not
empty. `reason` of a task that stays is `open`, `worktree`, `decision`,
`spec_convergence` or `dependency`; a client treats an unknown one as staying. `stay.tasks` holds at most
50. `history_deletion` is present only while something is left. A `draining` row means the
history is still being deleted; when only `provider` rows are left, the local history is
gone and a provider thread is not deleted yet: the engine retries by itself and the user
has nothing to do.

**`team.rounds.list`** `{team_id, before?, limit?}` → `{rounds: [{round, started_at,
refreshed_at, tasks, decisions, history_deleted}], has_more}`, newest first; `limit` is 20
by default and at most 50; `before` is a round number. There is no `next_before`: the next
page sends the last round's number as `before`.

**`team.round.get`** `{team_id, round, section?, before?, limit?}` → the round's header,
one page of `section` `tasks` (default), `decisions` or `updates`, newest first, with
`has_more` and, only when it is true, `next_before`, the whole number to send as `before`
for that section. The header `round` is an object. A page holds 50 rows by default and at
most. To a paired device the rows of `tasks`, `decisions` and `updates` have the same form
as the task summaries, decisions and updates it already reads, not the local form.

**`team.task.get`** also takes an optional `round`, and reads an archived task with its
history paged as on the board. Its `task` then has `archived_round`, a whole number that a
task still on the board does not have, also to a paired device. A `round` that does not
hold the task answers `task_not_found`.

A page is cut by rows (at most 50) and by bytes: it ends early before 256 KiB, well under
the limit of an answer to a paired device (ADR 0115, 0116).

Refusals: `team_busy`, `stale_team`, `request_expired`, `confirmation_required`,
`round_not_found`, `team_not_found`, `invalid_payload`, and `task_archived` from a command
that would change an archived task, which names the round in `error_message` only.

### Removing worktrees with a refresh (`teams.refresh_worktrees/1`)

Added 2026-12-29, for local clients only. A paired device and a peer link have no such
choice: `worktrees` from them is refused `invalid_payload`, and nothing is removed.

**`team.worktrees.list`** `{team_id, purpose: "refresh"}` answers the list `team.delete`
shows, with more rows locked (`blocked`), because the team lives on: the worktree of a task
that is not done, a member's own checkout and a folder the leader works in. Each row also has
`frees_tasks`, the number of tasks that leave the board when that worktree goes. A done task
with another place still to be cleaned, such as its temporary folder, is not counted and
stays with reason `worktree`.

**`team.refresh`** takes `worktrees: [{path, mark}]`, the ticked rows as they were listed.
Without it nothing is removed.

1. Everything that would refuse the refresh (§4, `stale_team`, the payload) is asked first.
   A refused refresh removes nothing.
2. The team then takes no new work: queued turns wait, and other `team.*` changes are
   refused `team_busy`. The same command id again waits for this run; another one is refused.
3. Each worktree is read again and removed only if it is still the one seen and nothing locks
   it. The main checkout and folders outside the team are never removed; branches are kept.
4. The board is split after that, so a task freed now moves to the round being closed. A
   worktree that could not be removed keeps its task and the refresh still completes.

The answer adds `worktrees: {removed: [path], kept: [{path, reason}]}`, also to a refresh
refused after removals began. An engine that stops during step 3 leaves no hold behind: what
was removed is recorded on the board, no round was closed, and the user refreshes again.

`tests/daemon/fixtures/team-refresh-v1.json` holds the JSON that every client shares. The engine's
tests read it and compare it with real answers, so it cannot drift from the code.
Its `sealedSessionMetadata` is `sessionMetadataPlaintext` sealed as the daemon seals session
metadata, from public test keys: a client decrypts it and finds `history_floor` inside.

### 6. Deleting old history (`delete_history`, off by default)

Only developers and reviewers, only what lies at or before the refresh. The conversation
keeps its id, number, title, generation and settings.

The refresh transaction records, per member, the last event cursor and the time, and
moves its old provider thread ids from the conversation into the purge row. A worker then
drains the rows in short slices with `busy_timeout=0` (as ADR 0093), after start-up and
after a refresh:

- events, replay events, cloud events and activity rows up to the cursor;
- large payloads, staged attachments, work report, older turn checkout and context rows up
  to the time;
- handoff transcript files of that member written before the time;
- media references that no remaining event names; if they cannot be read, nothing is released.
  Files are removed before their references are rewritten; a cleanup that cannot read,
  write or remove keeps the references and the work for a later pass;
- provider threads, through the existing `thread/delete` cleanup, which keeps a thread
  another conversation still uses. Providers without that call keep their own copy.

**The two queues.** Cut conversations and their provider threads wait in two tables, and
both follow the same rules:

- a read is bounded: one cut, or 64 threads, after the row last tried, then from the start;
- what fails keeps its row and is passed; the next pass takes the next one. A cut that is
  still draining is taken again, from the table its last pass ended at, so a pass that runs out
  of time without deleting anything still advances. A table of chunks and the table that tells
  their age stay in one pass;
- after a full round without progress nothing is rescheduled until the periodic work
  (15 seconds). The position is kept in memory: after a restart it starts from the first.

| Failure | What happens |
| --- | --- |
| SQL, media list, media file or transcript of a cut fails | the row stays; the other cuts go on |
| The finished cut cannot be removed from the queue | the same: passed, tried again later |
| The history of a deleted conversation cannot drain (ADR 0093) | it is retried; the cuts still run |
| A provider cannot delete a thread, or lacks the call | the row stays; later pages are reached |
| A provider never answers `thread/delete` | its slot is given back after 60 seconds; a late success still counts |
| Deleted conversations hold all four cleanup slots | cut threads have four slots of their own |
| A cut runs while a steer is unanswered | the steer's stored images are kept: `turn.steered` does not name them yet |
| A cut runs while a turn starts | cannot happen: its images are stored and `user.message` written without yielding |
| A tool result that is text, not a list | holds no media. Looking up one stored image elsewhere in the journal still expects lists; no such result was found in real data, so it is left |

A subscriber whose cursor lies before the cut gets the existing `cursor_expired` /
`session.reset` answer and reloads. A conversation deleted meanwhile drops its cursor
work and keeps the provider cleanup.

**Telling devices that keep a copy.** The refresh transaction also stores a lasting
`session_history_floor(session_id, generation, cursor, cut_at)`. The conversation carries
it as `history_floor: {cursor}` in the session list and in its sealed metadata. It is a
**lasting barrier, not a one-time delete**: a client deletes the events it holds with a
cursor at or before the floor, **and drops any such event it receives later**, because a
hosted service may still hold and replay it. It is part of the conversation's state, not an
event, so a device that was offline reads it at its next connection. A later refresh raises
it. A client that does not know the field keeps its copy.

Every path that reads a conversation carries the floor: the sealed metadata over a relay
and the session list over a direct connection. Over a relay a client trusts only the floor
inside the authenticated sealed metadata, never a readable field beside it, and the engine
sends no readable floor to a relay. A floor belongs to its `generation` and only rises; a
later read without the field keeps the old floor.

A refresh that deletes history seals and uploads the metadata of **each** developer and
reviewer again right after the transaction, without waiting for an event or a turn of that
member. What could not be sent, offline or because the engine stopped, is sent after it
connects or starts again.

The engine never sends such an event again: the refresh removes them from the pending
upload queue at once, and history pages, searches and subscriber replay answer only above
the floor, also while the rows are still being deleted.

Raising the conversation's `generation` was considered and rejected. Nothing changes the
generation of a live conversation today, while its number, navigation record, queued agent
messages, worktree context, client cursors, managed jobs and sealing key are all bound to
it; moving them all is a larger and riskier change than one field.

The deletion runs in the background. `team.get` lists the conversations not yet done
(`refresh.history_deletion`).

Not deleted: the leader's history, conversations outside the team, the team record itself
(rounds, task history), agent message and background job records, which have their own
retention, events a hosted service already holds, for which the daemon has no partial
deletion, and copies on clients that ignore `history_floor`. The dialog says that this
removes the history on this computer, the provider threads where the provider supports it,
and the copies of devices that support it.

## Failure table

| Case | Result |
| --- | --- |
| Engine stops during the refresh | the transaction rolls back or is complete |
| Engine stops after commit, before the answer | the refresh stands; the same command id returns the stored result; no second round |
| Engine stops while history drains | purge rows remain; drained again after start-up; every step can repeat |
| Two devices press at once | one round; the other gets `stale_team` |
| A command waited for an offline machine past `expires_at` | `request_expired`, nothing changes |
| A message or prompt arrives | before: it blocks (`messages_pending`, `member_running`); after: it runs on the new thread |
| A purge pass meets a busy writer | deferred and retried |
| Provider missing or `thread/delete` fails | the target stays and is retried; the refresh is not undone |
| Member removed, conversation or team deleted later | nothing to repair; see §2 and §6 |
| Write fails (full disk) | the refresh is refused and nothing changes |
| A device is offline while history is deleted | it reads `history_floor` when it returns |
| A hosted service replays old events after the delete | the client drops them by `history_floor` |
| An upload was pending, or history is read while rows drain | nothing at or before the floor is sent |
| Old journal | the tables are created empty; round 0 |
| Older daemon opens the journal afterwards | it ignores the tables: the archived tasks are not listed, old Updates show again; a newer daemon restores all. Deleted history is simply pruned to it |
| Older app, newer daemon | ignores `refresh` and sees the shorter board |
| Newer app, older daemon | no `teams.refresh/1`: the action and past rounds are hidden |
