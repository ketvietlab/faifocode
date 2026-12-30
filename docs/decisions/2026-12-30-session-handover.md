# ADR: A conversation hands over to a new context, on request or above a limit

Status: accepted (2026-12-30).

## Context

A long conversation that drives a browser resends its whole context with every request.
Compaction shortens it but the thread grows again, and repeated compaction loses detail in a way
the user cannot read. A team's leader can already hand over to a new context
(ADR 2026-12-29); an ordinary conversation could only compact or start over by hand.

## Decision

A conversation outside a team can hand over:

- on request, with `/handover` (Local IPC `session.handover`, feature `session.handover/1`);
- automatically, when the user sets a limit in Settings. It is off by default. A finished turn
  whose context is above the limit starts the handover, unless the conversation waits for the
  user, has a waiting message or live background work. Only Claude and Codex report the size.

1. The daemon opens a turn on the **old** context that asks for a note and no tools. The last
   agent message of that turn is the note, cut at 16 KiB. No agent tool is added, so it works
   for every provider, and the user reads the note in the transcript.
2. When the turn ends well with a note, the daemon stores it, writes the context floor, removes
   the native thread and records `session.context_reset` with reason `handover`.
3. The next turn opens a new thread and begins with the note, kept until a provider takes it.
4. While the note is written the conversation takes no steer, agent message or wake.
5. A failed, stopped or empty turn keeps the old context. So does a daemon restart during it:
   what the turn was for is kept in memory only.

`agent.options.apply` takes an optional `handover_tokens` (0, or 50,000 to 1,000,000); a client
that leaves it out does not change it.

## Alternatives

- The leader's rule, "only after a compaction that was not enough": it depends on when each
  provider compacts and reports the size, and spends one compaction first.
- A handover tool as the leader has: it needs agent tools in every conversation.

## Consequences

The new context knows only what the note says. The transcript stays readable to the user.
