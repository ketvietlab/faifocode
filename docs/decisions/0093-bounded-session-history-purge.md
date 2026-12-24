# ADR 0093: Bounded session history purge

Status: accepted; deletion commits atomically, physical history removal is bounded.
Amended 2026-12-24: the deletion transaction deletes no bulky history.

`session.delete` removed every row of a generation in one synchronous
transaction. A real `SessionHost` fixture measured 1,192 ms for 300k raw plus
300k replay rows and 256 MiB of chunks, blocking the daemon event loop and every
other journal writer for that time (#68).

The deletion transaction still commits the tombstone, provider/cloud cleanup
work, agent-state release, the `sessions` row and all small per-generation state
(background tasks, activity heads, replay projection, client cursors, staged
attachment manifests and contexts) together. Bulky history (large payload
manifests and chunks, staged attachment chunks, raw, replay and cloud events,
activity items and summaries) stays where it is. If the generation has any, a
`session_history_purge` marker is inserted in the same transaction and must
affect exactly one row; otherwise the deletion fails and rolls back.

The transaction first deleted one bounded batch of that history. On a large
journal the batch held the event loop for 0.4 to 1.1 seconds per long
conversation, once for more than 4 seconds, and removing a repository repeated
it for each of its conversations. Writing only the marker takes about a
millisecond whatever the conversation's length.

After commit the generation is unreachable: every read path is keyed by a live
session or joins `sessions`, and the tombstone prevents restoring that
generation onto leftover rows. Cloud event upload checks the live generation on
entry and again in its reply callback, so a 413 retry or late 202 cannot read,
seal, acknowledge or retry residual history. Cloud restore checks the live
generation before replaying a cached response page. Tombstone retention skips
identities that still have a purge marker. ADR 0055 is preserved: a failed or
ignored marker write cannot report success, and a purge statement that removes
nothing while rows remain fails its pass and keeps the marker.

`SessionHost` drains markers one pass at a time after a deletion, at startup and
on the 15-second deletion-work timer, and leaves 15 ms between passes for
commands. A pass deletes in slices of at most 64 rows and stops once 20 ms are
spent. Metadata retention runs once when the drain ends, not after each
deletion. Each pass is one transaction
with `busy_timeout=0`: a busy writer defers it for 250 ms, and a pass commits all
of its progress or none of it. A pass that makes no progress fails, keeps the
marker and is retried by the timer; so does a marker delete that does not remove
exactly one row. Batch limits are row counts, not a byte budget: payload
manifests are capped at one row and chunks at 32. The time limit is checked
between slices, so one slice of very large text rows, and the commit after it,
can still take longer.

Deleted history therefore stays on disk until the purge drains, normally within
seconds; it is never served. Low-space behaviour, process kill during a pass and
power-loss durability rely on SQLite transactions and are not separately
certified here. No schema change other than the new table, no command envelope
change and no UI change is included.
