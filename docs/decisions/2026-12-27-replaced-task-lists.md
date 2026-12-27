# The journal keeps only the newest task list of a conversation

Status: accepted
Date: 2026-12-27

## Context

Each time a background task starts, moves or ends, the daemon journals the whole task list of the
conversation as `tasks.changed`. A client that reads one replaces the list it had. The replay projection
(`replay_events`) kept every one of them without end. On one journal of 7.2 GB they were 4% of the rows and
a third of the projection's bytes: 1,285 MB, of which the newest list of each conversation took 2.6 MB.

Neither the detail retention nor the idle pass of [ADR 0037](0037-bounded-usage-retention.md) covers them,
and that pass only runs while no conversation is active, which on a busy machine is seldom.

## Decision

A maintenance pass removes task lists that a newer one replaced from the replay projection.

- **What stays.** The newest list of each conversation, always. Every list at or after the oldest event that
  a client or the relay has not acknowledged: those in the raw outbox `events`, and those after the lowest
  cursor in `client_cursors`, since a client that registers late is behind an outbox already emptied for the
  others. This pass only reads both. Rows of another generation, and those of a fork that is still being copied. A
  row that is a large-payload manifest, as in ADR 0037: a list over 256 KiB is refused when it is
  journaled, so there should be none, and this pass owns no payloads.
- **When.** Every 5 seconds while a sweep over the conversations is under way, then once a minute. It also
  runs while conversations are active. After a pass that took more than 50 ms the next one waits a minute.
- **How much.** At most 32 rows or 1 MiB in one transaction, and at most 128 conversations looked at. The
  pass does not wait for another writer; the next one repeats it. Where the sweep has come to is
  kept in memory only: after a restart it begins again, and what is gone costs it nothing.
- **Not when a list is journaled.** A failure to clean up would then undo the event that is being recorded.
- **The projection revision does not change.** This is an exception to ADR 0037. These rows never
  show in the transcript, and a new revision would make everyone who is scrolling load the history again each
  time a task moved. Cursors stay as they are; every reader already accepts a gap between two of them.
- **The settings for detail retention do not apply**, Forever and the switch for automatic retention
  included. As when the deltas of an item give way to its completion, no content of the conversation is lost.

## Measurements

A synthetic journal of 120 conversations with 12,000 task lists and 276,000 other rows, swept three times on
each disk of a Mac that was also building (load average 18 to 30), without the pauses between passes:

| | Internal disk | External disk shared with builds |
|---|---|---|
| File | 1,130 to 783 MB | 1,130 to 783 MB |
| Passes | 372 | 372 |
| Median pass, by round | 2.5, 2.9, 2.3 ms | 20.7, 10.4, 3.6 ms |
| Longest pass, by round | 16, 278, 14 ms | 1,992, 1,319, 292 ms |
| Passes over 50 ms, by round | 0, 1, 0 | 91, 100, 38 |

The aim was 50 ms for the longest pass. The external disk does not meet it, and one pass on the internal disk
did not, for a reason that was not looked into. On the external disk the cause is SQLite's automatic checkpoint, which now and then falls into the
commit of a pass: with it switched off for a test, no pass took more than 22 ms. A smaller pass does not help. With
16 rows instead of 64, in three alternating rounds, about as many passes were slow: 38 to 48 a sweep against
39 to 41. So the
passes stay small and a slow one is followed by a longer rest, which spreads the slow ones out but does not
make them faster.

## Consequences

- On a slow disk a pass can hold up the daemon for as long as a checkpoint takes. Moving checkpoints off the
  daemon's main thread would concern every write to the journal and is not part of this decision.
- At 5 seconds a pass, 12,000 old lists take about half an hour, and longer on a disk where passes are slow.
- Removed lists cannot be brought back. The export of a conversation (`faifocode.conversation-export/1`)
  writes every row of the projection, so it now has the newest list and those not yet acknowledged, not the
  history of the task bar.
- Pages freed during a turn are used again by what is journaled next. The file itself gets smaller in the
  idle pass, as before.
- A client that has not acknowledged for a long time holds its lists back, as it does with raw events.
- An older version reads the journal as before: the schema is unchanged.
