# An approval question has a local and an outgoing copy

Status: accepted
Date: 2026-12-24

## Context

Before a command runs, a person at the Ask permission reads an approval question. The same question
is journaled, sent through the relay and shown on phones, where values that may be secret must not
go. One text cannot do both: what is safe to send is not always all of what will run.

## Decision

The daemon keeps two copies of each approval question (`runtime/ApprovalQuestion.h`):

- **Local.** The whole command, file change or tool input, its directory, and the environment
  variables it sets, with their values, or removes. It exists in the daemon's memory only, while the
  question is pending. The local socket gets it, which serves this machine and SSH: in the live
  `approval.requested` event, in `session.pending_approvals` and in `session.transcript_window`.
- **Outgoing.** The journal, the relay, phones and event replay get this one. Values that may be
  secret are left out, `command` is cut at 4096 characters, and `reason` names the environment
  variables. `reason` also says when something is hidden or cut and where to read all of it. A
  worktree setup shows its commands as they were recorded, never the script around them; when that
  record may be cut, `reason` says so and only the local copy shows the script.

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

A question says what a yes allows, or names the part that nobody told FaifoCode; it never guesses.
For what Codex asks (`runtime/CodexApprovals.h`):

- **Command.** The extra permissions it asks for, one on each line, and the network host. Input for a
  terminal that is already running says which terminal; Codex does not say what runs there.
- **File change.** Codex's request names only an item, so the daemon keeps what Codex last said that
  item changes, in memory, until the item or its turn ends. The local copy has every file, where it
  moves to and what changes in it. The outgoing copy has the files only. What is kept is bounded, and
  the question counts what is left out. When Codex has not said which files, the question says so.
- **Tool of an MCP server.** All of its input, or that Codex did not send it.

For a tool call of any provider, the outgoing copy leaves out every string that looks secret and
every value whose field name does, at any depth. The names are matched by part, so `author` or
`token_count` is hidden as well; the question then says that something is hidden. The same rule
covers a command given as a list of arguments, where the value after an option such as `--token` is
an entry of its own, and permissions this version does not know. It is applied to the JSON value,
before that becomes text.

No text goes out as it came. In a provider's question, everything but the identifiers `item_id` and
`request_type` is redacted, value by value, also a field that is added later. In a background
command's question, so are its title, directory and agent settings. Each value is redacted before it
becomes part of a sentence, and a name that a provider's own message repeats is taken out there too.
Two tests replace every text of a request in turn and check the whole outgoing copy, including which
fields it has (`noTextOf...` in `ApprovalQuestionTest` and `CodexApprovalsTest`).

FaifoCode answers these requests for one time only. It does not offer the wider choices that Codex
has, such as for the rest of the session or for every similar command.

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
