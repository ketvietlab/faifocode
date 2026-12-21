# What the host adds to a leader's context

Extends [ADR 0114](0114-agent-teams.md) §7 and §11,
[ADR 0139](0139-idle-compaction.md) and
[ADR 2026-12-14](2026-12-14-team-planning-by-pull-request.md).

A provider keeps every turn's text in its thread. What FaifoCode adds to each turn
is therefore paid for again on every later request, and a leader, whose turns are
mostly started by its team, collects many copies of the same guidance, digests and
images. Compaction does not remove the cause: the copies come back.

## Rules once, facts each turn

What a rule means is in the host instructions (`toolInstructions`,
`teamInstructions`), which a thread holds once. A turn carries only what is true of
that turn, in one line that also stands alone, because an existing Codex thread may
not read new host instructions until its next compaction:

- `<faifocode_agent_turn>`: another agent's message started the turn, whether a
  reply is expected, and that no matrix or `work_report` is wanted.
- The message envelope: sender, message ID, what it replies to, and that it is from
  an agent and grants nothing.
- `FaifoCode execution context`: the worktree and its revision. The whole notice,
  which tells the agent to read the target worktree again, is sent until a turn that
  carried it completes on the same thread, revision and directory. Later turns end in
  `(unchanged)`. A failed turn, any compaction, also one told after its turn completed, a
  new thread, another checkout and a daemon restart all send it whole again; the marker
  is only in memory, so a doubt repeats the notice and never drops it.
- `Team planning`: open or closed, with the plan branch. Guards on task creation and
  on the planning checkout are the daemon's and did not change.

Host instructions stay free of goals, numbers and paths, so the provider's prompt
cache keeps one prefix for all conversations.

## A digest says what to act on

`teams/TeamDigest` writes the leader's digest. Updates that need the leader keep a
`[needs you]` line each, tasks that have one come first, and the same line said twice
about a task is written once. Of a task's other updates, notes, criteria marks, check
and workflow notices, moves and plan changes become one line: counts, the newest check
result and the start of the newest note. Blocks, verdicts, decisions, waits,
developers without work and updates about the team keep their own lines. Text is cut between characters, and a
line break in a member's text cannot start a line. Two lines are the same only when their
whole text and data are; a line that was cut names the call that
reads on. A blocked task's question is recorded and compared whole, no longer its first 500
characters.

A digest stays within 40 lines and 8 KiB, of which what does not need the leader may
take 3 KiB. Its delay and what starts one did not change, but it is looked for among
all waiting updates: before, 500 routine ones hid every later one that needs the leader.
A digest reads the whole backlog and so clears it.

Nothing is lost to the summary: `team_status updates_before=<id>` reads the journal's
updates below an ID, newest first, at most 20 and 16 KiB a page, with
`next_updates_before` for the page after. Each carries its data, such as check counts, the
head commit and a workflow's conclusion; a field past 4 KiB of data is named in
`data_left_out`. The digest names its ID. It works after a restart, and only for the
member who is the leader at the time of the call.

## Tool schemas

`tools/list` of `faifocode_agents` shows a role only the fields it may use:
`team_task_update` lists the leader's or the developer's fields, `updates_before` is
the leader's. The daemon still refuses the others. Descriptions no longer repeat what
the host instructions say. Loading stays the provider's: Claude reads the
`anthropic/alwaysLoad` hint and searches for the rest; Codex loads MCP tools on use.

Codex's own `additional_tools` block is not FaifoCode's. In the threads examined it
held only Codex's built-in tools and plugins and no `faifocode_*` tool, and the
app-server protocol has no setting for its text, so this decision does not reduce it.

## Images

Codex's app-server accepts a `detail` for each image (`auto`, `low`, `high`,
`original`) from 0.142.1, the oldest version FaifoCode supports. FaifoCode sent none, and
current threads then record `original`. An image in a message to a leader on Codex now
has `high` unless its sender chose another. One the host cannot offer again, because it
came inline or the media store did not keep it, has `original`. `high` keeps 2,048
pixels a side and 2,500 patches; an image within that is the same at both. For a larger
one the turn names the stored original, which the leader can open at `original` detail
with Codex's image tool.

The user's message, the media store and every client keep the whole image. The host
sends an image once, with its message; later turns and resumed threads carry none. A
transcript for a new provider or a fresh context names each image and its stored file
instead of copying it.

## Limits

- An image stays in the provider's thread until the provider compacts it. The host has
  no supported way to replace it with a reference, and does not edit provider history.
- Images a provider's own tool makes carry the detail that provider chose.
- Claude and the ACP providers accept no detail and scale images themselves; their
  turns are unchanged.
- Reading a stored original follows the conversation's own permissions.
- Text already in a thread stays there until its next compaction.

`faifocode_leader_context_budget_tests` measures each part on synthetic input and holds
it to a bound. It prints bytes; tokens depend on the provider.
