# `/compact` runs through FaifoEngine

Status: accepted
Date: 2026-12-21

## Context

Desktop offered `/compact` only on the direct Codex transport. Through FaifoEngine, which runs
every conversation today, no provider had `threadCompact`, so the command was hidden and refused.
The daemon has compacted conversations on its own since [ADR 0139](0139-idle-compaction.md), so
the provider calls exist; only a request from the user was missing.

The providers differ in what they offer and in what their answer proves:

| Provider | Command | Known from | Proof that it compacted |
| --- | --- | --- | --- |
| Codex | `thread/compact/start` with only `threadId` | the protocol dialect | a `contextCompaction` item |
| Claude | the prompt `/compact` on the resumed session | the bundled sidecar | `compact_boundary` |
| Copilot, Antigravity | the ACP prompt `/compact` | `available_commands_update`, per ACP session | none known |
| Cursor | the CLI has `/compress` | no evidence that ACP offers the same | not offered |

A successful answer alone may mean that there was nothing to compact.

## Decision

### A separate operation

Local IPC gets `session.compact`, announced as the feature `session.compact/1`. Its payload has an
optional `expected_context_revision` and an optional `provider`. Any other field, such as text or
an attachment, refuses the request, because dropping it silently would lose what the user sent.
It is not a flag on `session.start_turn`: an older engine would ignore the flag and send
`/compact` as an ordinary prompt. Desktop refuses with an explanation when the engine lacks the
feature. Control v2 clients get `unknown_operation`.

The engine runs the compaction turn of ADR 0139 with `compaction: "manual"`. Session, generation,
provider, native thread and context revision stay as they were. Just before the command is written
the engine checks them again, and also that the user has not stopped it.

A team leader's request first waits for its integration checkout, like a turn. The engine then
repeats the request with the context revision that preparation left, and adds no other field.

### Refusals

Nothing is sent to the provider, and the answer says why, when:

| Code | When |
| --- | --- |
| `invalid_payload` | the request carries text, attachments or another unknown field |
| `session_busy` | a turn runs, starts or is being stopped |
| `nothing_to_compact` | there is no native thread, or the next message starts a fresh context |
| `provider_changed`, `stale_context` | the conversation is not the one the user saw |
| `decision_pending` | the agent waits for an answer to its question |
| `agent_message_pending`, `team_change_pending` | another turn or a change is waiting |
| `background_work` | background work of the conversation has not ended |
| `compact_unsupported` | the provider, or this ACP session now, does not offer the command |
| `session_archived`, `journal_recovering` | the conversation cannot start a turn |

A refused `/compact` never becomes a prompt. Desktop refuses the command with anything after it,
whichever whitespace separates them, also while a turn runs, and keeps the draft.

Manual and Team post-turn compaction defer to messages that can start a turn. An acknowledged
assignment can remain in the Team outbox until its next retry. An assignment can also
wait there for a dependency or for the member's active task. Neither entry alone blocks
compaction. A queued message ready for delivery or a message already releasing still
takes priority.

### ACP

The ACP adapter keeps, for each bound ACP session, whether the last `available_commands_update`
named the adapter's compact command. Only the exact name counts, and each update replaces the one
before. Copilot and Antigravity declare the name `compact`; Cursor declares none until its
`/compress` is shown to work the same over ACP.

The flag ends with the ACP session it came from: a new session, a stopped process or another
provider starts without it. After an engine restart the command is therefore unknown until a turn
has run, and `/compact` is refused with that explanation. Every turn loads the conversation's ACP
session, and one with the agent tools does so in a new process. The command is withdrawn until that
process has loaded the session, so a failed load leaves it withdrawn. There the adapter waits up to
five seconds for the list, or until the user stops the compaction. It never compacts a session
other than the conversation's own.

The command is sent as exactly one text block. The agent's guidance is left out of that prompt and
sent again with the next message.

`session.list` rows carry `compact_supported: true` while the command is offered. A change is
pushed as the notice `session.compact_support` with `session_id`, `session_generation`, `provider`
and `supported`. It is not journaled, because it describes a running process.

### What the end says

`turn.completed` of a manual compaction carries the boolean `compacted`, true only when the
provider's native marker arrived in that turn. The transcript then says "Context compacted", and
otherwise "/compact finished without confirming a compaction". A failed or stopped one is named as
such and leaves the conversation ready.

A manual compaction does not answer or raise a question to the user. A confirmed one replaces the
idle compaction like any other. One without a marker leaves the idle schedule as it was.

The automatic thresholds of ADR 0139 and native auto-compaction do not change.

## Consequences

- `threadCompact` is now in the capability lists of Codex and Claude. The slash menu and the usage
  popover's Codex button follow it.
- An ACP agent that offers a compact command under another name needs evidence and a declared name
  first.
- Phones and other control v2 clients cannot ask for a compaction yet.
