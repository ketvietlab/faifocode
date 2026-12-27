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
  runs while conversations are active. After a pass that took more than 50 ms the next one waits a minute,
  and so it does after a copy of the log that took more than 250 ms, counted from the end of the copy.
  The longest copy measured on an internal disk took 33 ms; a slow disk is given time for other work.
- **How much.** At most 32 rows or 1 MiB in one transaction, and at most 128 conversations looked at. A pass
  takes up no further row or conversation once it has run for 10 ms, and removes what it has chosen by then.
  Every pass gets on by at least one row or conversation, so that a slow machine does not stop the sweep.
  The limit is on the work a pass takes up: a single read or commit that the machine holds up can still take
  longer. The pass does not wait for another writer; the next one repeats it. Where the sweep has come to is
  kept in memory only: after a restart it begins again, and what is gone costs it nothing.
- **The commit of a pass does not wait for the disk.** The daemon's connection has `synchronous=FULL`. For a
  pass it is `NORMAL`, set before the transaction begins and put back after it ends, since SQLite does not
  change it inside one. The daemon reads the value back; if it is not `FULL` it warns and tries again before
  the next pass. This is safe: a power cut can only undo the last removals, and a later pass repeats them. The
  next commit with `FULL` syncs the log together with the frames before its own.
- **Copying the log back is left to another thread.** Now and then a commit fills SQLite's write-ahead log,
  and SQLite then copies it into the file before that commit returns. In a pass that would hold up the
  daemon's main thread, and with it the requests of clients, for as long as the disk needs. So automatic
  checkpoints are off on the daemon's connection during a pass, and one that removed rows starts a thread
  that opens a connection, runs `wal_checkpoint(PASSIVE)` and closes it. One copy runs at a time and no pass
  starts before it has ended.
- **Automatic checkpoints always come back:** when the copy ends or fails, at once when there was nothing to
  remove or no thread to be had, and after 30 seconds if the copy is stuck, so that the log does not grow
  without end. The longest copy measured, on a busy external disk, took 19 seconds. One that is still going
  then finishes undisturbed: SQLite skips an automatic checkpoint while another one runs. The daemon waits
  for the thread before it closes the journal, because the next start needs the file to itself.
- **The pass itself stays on the main thread.** On a connection of its own it would be one more writer. A
  transaction of the daemon that reads before it writes would then fail with `SQLITE_BUSY_SNAPSHOT` when the
  pass commits in between, and waiting does not cure that.
- **Not when a list is journaled.** A failure to clean up would then undo the event that is being recorded.
- **The projection revision does not change.** This is an exception to ADR 0037. These rows never
  show in the transcript, and a new revision would make everyone who is scrolling load the history again each
  time a task moved. Cursors stay as they are; every reader already accepts a gap between two of them.
- **The settings for detail retention do not apply**, Forever and the switch for automatic retention
  included. As when the deltas of an item give way to its completion, no content of the conversation is lost.

## Measurements

A synthetic journal of 120 conversations with 6,000 task lists and 138,000 other rows, swept twice on each
disk of a Mac that was also building (load average 15 to 48), without the pauses between passes. Events were
recorded without pause while the log was copied, and for comparison 1,000 of them before the sweep, 10 ms
apart. Both rounds of a disk are given.

| | Internal disk | External disk shared with builds |
|---|---|---|
| File | 560 to 391 MB | 560 to 391 MB |
| Passes | 184 | 184 |
| Longest pass | 3.9, 9.7 ms | 2,082, 109 ms |
| Passes over 50 ms | 0, 0 | 63, 1 |
| Longest copy of the log, on its thread | 33, 27 ms | 19,000, 791 ms |
| Longest event write during a copy | 7.6, 7.9 ms | 1,602, 688 ms |
| Event writes over 50 ms during a copy | 0 of 755, 0 of 1,014 | 512 of 11,072, 20 of 971 |
| Longest event write without a clean-up | 2.9, 2.6 ms | 15, 11 ms |

The aim was 50 ms for the longest pass. The internal disk meets it, the external one does not, and there an
event recorded during a copy also takes clearly longer than one without a clean-up. In an earlier round on
that disk, one without a clean-up took 1,537 ms, so other work on the disk plays a part as well.

An earlier version, without the thread, was measured on a journal twice as large, in three rounds of 372
passes. On the internal disk 0, 1 and 0 passes took more than 50 ms, the one 278 ms for a reason that was not
looked into; on the external disk 91, 100 and 38, up to 1,992 ms. The rounds differ too much to say that the
thread makes passes faster. What it does is keep the copy off the main thread. A smaller pass did not help
either: with 16 rows instead of 64 about as many were slow.

## Consequences

- With the data directory on a slow external disk, a pass, or an event recorded while the log is copied, can
  still hold up the daemon: for up to about 2 seconds in these measurements. The copy no longer runs on the
  main thread, but both use the same disk. By default the data directory is in the user's home, which is
  usually on an internal disk.
- Every other write to the journal checkpoints as before, on the main thread.
- At 5 seconds a pass, 12,000 old lists take about half an hour, and longer on a disk where passes are slow.
- Removed lists cannot be brought back. The export of a conversation (`faifocode.conversation-export/1`)
  writes every row of the projection, so it now has the newest list and those not yet acknowledged, not the
  history of the task bar.
- Pages freed during a turn are used again by what is journaled next. The file itself gets smaller in the
  idle pass, as before.
- A client that has not acknowledged for a long time holds its lists back, as it does with raw events.
- An older version reads the journal as before: the schema is unchanged.
