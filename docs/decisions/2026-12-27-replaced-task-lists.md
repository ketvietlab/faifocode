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
  The longest copy measured on an internal disk took 53 ms; a slow disk is given time for other work.
- **How much.** At most 32 rows or 1 MiB in one transaction, and at most 128 conversations looked at. A pass
  takes up no further row or conversation once it has run for 10 ms, and removes what it has chosen by then.
  Every pass gets on by at least one row or conversation, so that a slow machine does not stop the sweep.
  The limit is on the work a pass takes up: a single read or commit that the machine holds up can still take
  longer. The pass does not wait for another writer; the next one repeats it. Where the sweep has come to is
  kept in memory only: after a restart it begins again, and what is gone costs it nothing.
- **The commit of a pass does not wait for the disk.** The daemon's connection has `synchronous=FULL`. For a
  pass it is `NORMAL`, set before the transaction begins and put back after it ends, since SQLite does not
  change it inside one. This is safe for the pass: a power cut can only undo the last removals, and a
  later pass repeats them. The next commit with `FULL` syncs the log together with the frames before its own.
- **Nothing else is written before `FULL` is back.** The daemon reads the value back. If the setting cannot be
  restored, it closes the connection, which also undoes a transaction left open, opens a new one and checks
  that one. If that fails too, the journal stays closed: every write fails and is reported as failed, instead
  of being reported as stored and then lost with the power. The next pass tries to open it again.
  Neither this nor the copy of the log ever makes a journal: both open the file with `mode=rw`, which fails
  where there is none. An empty file is not even opened, since SQLite would delete the log beside it, and a
  database of another format is not taken for the journal.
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

A synthetic journal of 120 conversations with 6,000 task lists and 138,000 other rows, on a Mac that was also
building (load average 14 to 33). The sweep makes the file 391 MB instead of 560. A started engine swept the
journal while a client sent it requests without pause: `session.list`, which reads, and `client.ack_cursor`,
which writes, in turn. There were three rounds on the internal disk and one on an external disk shared with
builds. The sweep did not wait its 5 seconds: about 0.1 seconds lay between two passes, so that far more
requests met one than in use.

The time a pass itself takes on the main thread is the most that it can add to a request that meets it:

| | Internal disk | External disk |
|---|---|---|
| Passes | 185, 184, 184 | 201 |
| Median pass | 3.2, 3.4, 3.0 ms | 3.0 ms |
| Longest pass | 24.2, 11.4, 11.5 ms | 84.3 ms |
| Passes over 50 ms | 0, 0, 0 | 3 |
| Longest copy of the log, on its thread | 39, 53, 20 ms | 406 ms |

The aim was 50 ms for the longest pass, and the internal disk meets it. On the external disk 3 passes of 84, 71
and 68 ms miss it. The thread computed for 0.7 to 1.4 ms in each of them, their commits took 0.1 ms, and the
engine rested for a minute after each. So these passes waited for the machine and did not have too much to do.
11 to 26 ms of them passed in the search for rows; the measurement does not tell where the rest did.

How long the requests took, as number / median / longest / over 50 ms:

| | Without a sweep | During a sweep, those that met a pass | During a sweep, all others |
|---|---|---|---|
| `session.list`, internal 1 | 406 / 33.1 / 81.7 ms / 8 | 122 / 32.3 / 189.7 ms / 21 | 333 / - / 82.5 ms / 10 |
| `session.list`, internal 2 | 411 / 32.8 / 62.9 ms / 8 | 133 / 34.2 / 89.3 ms / 18 | 322 / - / 120.5 ms / 9 |
| `session.list`, internal 3 | 434 / 31.4 / 57.3 ms / 3 | 132 / 30.4 / 63.4 ms / 9 | 350 / - / 62.8 ms / 7 |
| `session.list`, external | 387 / 32.9 / 67.7 ms / 4 | 147 / 32.9 / 137.4 ms / 25 | 458 / - / 85.2 ms / 22 |
| `client.ack_cursor`, internal 1 | 406 / 14.5 / 55.1 ms / 1 | 70 / 11.9 / 26.5 ms / 0 | 385 / - / 23.2 ms / 0 |
| `client.ack_cursor`, internal 2 | 411 / 14.6 / 18.1 ms / 0 | 56 / 13.2 / 30.1 ms / 0 | 399 / - / 33.1 ms / 0 |
| `client.ack_cursor`, internal 3 | 433 / 13.8 / 20.0 ms / 0 | 57 / 12.7 / 19.9 ms / 0 | 426 / - / 22.4 ms / 0 |
| `client.ack_cursor`, external | 388 / 15.6 / 697.6 ms / 3 | 73 / 18.4 / 321.4 ms / 11 | 531 / - / 328.7 ms / 16 |

A long request is more likely to meet a pass, so the middle column leans towards slow ones. All requests of a
sweep together lean to neither side: on the internal disk 74 of 1,392 `session.list` took more than 50 ms, 5%,
against 19 of 1,251 without a sweep, 1.5%. So a sweep does slow some requests down, though the median stays the
same. The longest one that met a pass took 189.7 ms, in a round whose longest pass was 24.2 ms; what else held
it up is not known.

Earlier versions explain the choices above. While a commit of a pass still waited for the disk, passes on the
external disk took up to 2,082 ms, and 63 of 184 more than 50 ms in one round. Before the time limit, one round
on the internal disk with requests had 10 of 184 passes over 50 ms, up to 90 ms, and another round of the same
code none. A smaller number of rows did not help: with 16 instead of 64 about as many passes were slow.

## Consequences

- With the data directory on a slow external disk, a pass can still hold up the daemon, for up to 84 ms in these
  measurements, and a request that writes while the disk is busy for longer: up to 329 ms during a sweep, and
  698 ms without one. By default the data directory is in the user's home, which is usually on an internal disk.
- Every other write to the journal checkpoints as before, on the main thread.
- At 5 seconds a pass, 12,000 old lists take about half an hour, and longer on a disk where passes are slow.
- Removed lists cannot be brought back. The export of a conversation (`faifocode.conversation-export/1`)
  writes every row of the projection, so it now has the newest list and those not yet acknowledged, not the
  history of the task bar.
- Pages freed during a turn are used again by what is journaled next. The file itself gets smaller in the
  idle pass, as before.
- A client that has not acknowledged for a long time holds its lists back, as it does with raw events.
- An older version reads the journal as before: the schema is unchanged.
