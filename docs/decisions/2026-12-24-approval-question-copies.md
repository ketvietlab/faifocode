# An approval question has a local and an outgoing copy

Status: accepted
Date: 2026-12-24

## Context

Before a command runs, a person at the Ask permission reads an approval question. The same question
is journaled, sent through the relay and shown on phones, where values that may be secret must not
go. One text cannot do both: what is safe to send is not always all of what will run.

## Decision

The daemon keeps two copies of each approval question (`runtime/ApprovalQuestion.h`):

- **Local.** The whole command, its directory, and the environment variables it sets, with their
  values, or removes. It exists in the daemon's memory only, while the question is pending. The local
  socket gets it, which serves this machine and SSH: in the live `approval.requested` event, in
  `session.pending_approvals` and in `session.transcript_window`.
- **Outgoing.** The journal, the relay, phones and event replay get this one. For a background task,
  values that may be secret are left out, the command is cut at 4096 characters, and `reason` names
  the environment variables. `reason` also says when something is hidden or cut and where to read
  all of it. A worktree setup shows its commands as they were recorded, never the script around
  them; when that record may be cut, `reason` says so and only the local copy shows the script.

An agent's own connection reads neither: `session.pending_approvals` is not one of its operations,
and it receives no conversation events.

Both copies follow the same rules:

- `command_complete` says whether `command` is all of it. A daemon older than this decision does not
  send the field, and the card then says that the command may be incomplete.
- Line breaks and tabs stay. Other control characters, formatting characters (bidirectional and
  zero-width ones), blank characters other than the space, and unassigned ones are written as
  `\u{...}` (`modules/tools/src/VisibleText.h`).
- Redaction takes out at least what `sanitizeCloudText()` does. The control characters that drops
  are put back outside those parts, and the result is redacted once more with its lines.

A local question takes at most 192 KiB, so a page of pending questions always holds it. At the Ask
permission, a background command that does not fit is refused with `command_too_long_to_review`; the
agent can put it in a script file. A provider's own request already waits for an answer, so it is
asked about and says that it could not be shown in full.

The cards on This Mac and for a remote machine take their content from one place
(`modules/ai/src/agent/ApprovalDetails.h`). The number of lines and characters, and any long run of
blank lines or spaces, is stated below the command. The buttons come after everything there is to
read.

## Consequences

- The exact copy cannot be read back later: a settled approval in a restored transcript shows the
  outgoing copy.
- `session.events_after` returns the outgoing copy to local clients too. They read pending questions
  from `session.pending_approvals`.
- A phone can still allow a command whose text was cut or partly hidden; its question says so.
