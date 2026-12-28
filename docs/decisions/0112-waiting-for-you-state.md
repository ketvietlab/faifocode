# ADR 0112: Waiting for you

Status: accepted (2026-11-11, #125).

## Context

A finished turn whose answer asks the user to approve or decide something looked
exactly like finished work: the sidebar showed the Completed tick, so approvals
sat unnoticed. `needsInput` covers only a running turn blocked on a question or a
permission request.

## Decision

- The daemon owns the state. `turn.completed` carries `"awaiting_reply": true`
  when a turn that finished normally (status empty, `completed` or `ready`)
  waits for the user. The flag is stored in the journal (`awaiting_reply`
  column), listed by `session.list` and survives a daemon restart. Feature:
  `session.awaiting_reply/1`.
- Two signals set it:
  - explicit: the agent calls the `faifocode` MCP tool
    `request_user_decision { summary }` during the turn (daemon operation
    `agents.request_user_decision`). Session instructions tell every agent to
    call it when the final answer needs approval;
  - fallback heuristic: the last paragraph of the final answer, after removing
    fenced code, is a direct question (ends with `?` or `？`, ignoring trailing
    emphasis, quotes and brackets). Tables and quotes do not count. A plain
    summary that asks nothing never sets it.
- It clears when the user sends a message, when a turn starts, when the
  conversation is forked, and on `session.mark_done` (row menu: Mark as done).
- Desktop shows **Waiting for you**: the sidebar row uses
  `faifo::ConversationStatus::AwaitingReply` (`help` in `accent-text`), the header
  badge uses the Info tone. A running turn always wins over the flag.
- The Dock badge counts conversations waiting for the user and nothing else;
  unread completions keep their own row mark. A worktree shown in two windows
  counts once (`WaitingBadge`).
- The paired phone reads the same `awaiting_reply` field from `session.list`
  and from `turn.completed`, which the cloud projection passes unchanged. The
  phone app renders its own count.

### Structured conversation replies

`request_user_decision` also accepts optional `choices`. A plain summary still
only requests a typed reply. With choices, the MCP call takes a single-line
`summary` up to 600 UTF-16 code units and two to four choices. Each choice has
an `id` (1–32 ASCII letters, digits, underscores or hyphens), `label` (1–80)
and `reply` (1–320), and may set `recommended` (boolean) on at most one choice,
which the desktop card shows as its primary button. The stored choice carries
`recommended: true` only on that choice. Labels and replies are plain text.
Duplicate IDs, equivalent visible labels, invalid types, control text, a second
recommended choice and unknown fields are rejected before altering the request.

The desktop card answers optimistically: a click shows the chosen reply as sent
at once and keeps the choices locked while the daemon starts the turn. A team
leader's turn can first have to fetch and prepare its integration checkout (up to 20
seconds for the fetch) when that checkout is missing or on another branch, so the
client waits up to 60 seconds for the daemon's answer and puts the card back with
the error only on a refusal or that timeout.

A structured request is published in the successful turn's
`turn.completed.decision_request`, after the agent's answer. The daemon supplies
`request_id`, its revision, the conversation and generation, the local turn
sequence, and the execution context revision pinned at turn submission. A request
from a still-running turn cannot offer actionable choices in a different checkout
selected for the next turn. A card that carries
`team_decision_id` is the exception: it answers the team's decision, which runs in no
checkout, so a later context revision does not expire it (see
[ADR 0114](0114-agent-teams.md)). An identical registration retry
in the same turn returns the same receipt. A different structured registration
supersedes it. A later summary-only registration also supersedes it, without
offering actions. An interrupted or unsuccessful turn does not offer actions.

Scope belongs in both the question and the suggested reply. The client should
make the exact reply available when presenting the action. A choice represents
an owner chat reply only, never a provider or tool approval or a Team Decision.
No action is selected automatically and a question detected by the heuristic
cannot produce choices. The composer is still available for a different answer.

The local daemon advertises `session.decision_reply/1` and reports the active
request ID in the transcript-window snapshot. Local owner IPC can send
`session.decision.answer` with the session ID and generation in the envelope
and `request_id`, `revision`, `turn_sequence`, `expected_context_revision`
and `choice_id` in the payload. A paired device can also send this command after
the cloud layer verifies its sender signature and scope; the host requires that
verified sender attribution and does not grant it local-owner transport privileges.
Unverified relay connections and agents cannot invoke this operation. See
[ADR 0116](0116-teams-on-paired-devices.md#single-conversation-decision-replies).
The host resolves the reply from the stored request, never from
input supplied by the caller. No provider permission or execution option changes.
`expected_context_revision` is always the card's recorded `context_revision` (the
`open_question.expected_context_revision` of the session list), not the conversation's
current one. A client disables a plain card's choices once the conversation's context
revision is newer, and keeps those of a `team_decision_id` card enabled while the
transcript marks it `decision_open`.
A reply waits for deferred leader checkout preparation when needed, but cannot
follow a move or fall back to a different directory if its checkout is missing
or points at a different repository.

For a card without `team_decision_id` (a team card starts no turn, see ADR 0114), the
existing turn-acceptance transaction stores the reply as a single
`user.message`, including host-attributed `decision_reply` metadata. It then
records a private launch intent in the same transaction. An exact retry returns
the existing receipt without scheduling a second turn. A competing choice
cannot replace it. If the journal rejects the turn, no ghost message is queued
and the owner can try again. On restart, a previously accepted but undispatched
turn resumes from its intent only if the original execution scope is still
available. A leader must still be on the recorded team's integration checkout
branch or the exact Planning checkout and round. The intent survives provider
initialization and session preparation queues. The adapter consumes it at the
outgoing prompt write boundary, after rechecking the host's execution scope.
Stop removes an undispatched intent durably and ends the local turn immediately,
without waiting for provider initialization. A queued callback cannot revive the
stopped turn or affect a newer turn. The host retires that turn's dedicated
provider transport. If a shared ACP transport is still settling native session
setup, the next message receives a retryable `provider_preparation_pending`
refusal before journaling. Retrying the same command after setup drains does
not duplicate the message. A Desktop retry uses the current daemon execution
policy, not the refused submission's permission. A previously read-only message
cannot gain write access through Retry. The daemon rejects a stale session,
provider or checkout and checks the admitted policy again at prompt dispatch.
Permission changes cannot overtake a turn once preparation has started.

The Desktop records an image's SHA-256 with the unsent input, scoped to that
conversation and discarded with the unsent message. Retry verifies up to five
PNG or JPEG images, each at most 4 MiB. Only bytes matching the original digest
enter a private, turn-owned temporary file for the provider. A missing, changed,
unsupported or unreadable image refuses Retry before journaling, so the owner can
discard the unsent message and reattach it explicitly. No provider gets the
original path on Retry. An older daemon that does not return the retry provider
binding cannot receive a Desktop retry.
Once stopped or once dispatch may have reached the provider, the reply is never
replayed automatically. Recovery does not create a second owner message.

A later turn, generation or execution context makes old choices read-only in
both live events and restored transcript windows.
Mark as done journals `decision.dismissed` and sends no owner response. Neither
composer text nor a new automatic turn becomes a structured decision reply.

## Consequences

- Turns of every provider are covered by the heuristic; agents that call the
  tool are marked even when their answer does not end with a question.
- Agent-to-agent replies sent with `expect_reply` are not inspected yet; a
  waiting conversation marks itself only through its own final answer or tool
  call.
