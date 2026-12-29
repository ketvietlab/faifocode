# ADR 0106: The agent reports work through a tool and FaifoCode renders it

Status: accepted (Jay, 2026-11-10). Extends ADR 0027. Implements #404; mock #403.

## Context

Every user-started turn ends with a progress matrix, which `responseGuidance()` asks
for. The matrix is free-form markdown that the agent rewrites each turn:
- items are renamed, merged or dropped between turns;
- counts are typed by hand, so they can disagree with the rows;
- nothing links an item in one turn to the same item in an earlier turn.

The report reads as fragments rather than one record of the conversation's work. The app
cannot count it, filter it or show it anywhere else.

## Decision

- **Tool.** The faifocode_agents MCP server gains `work_report`. Its call carries an
  optional `title` and up to 50 `items`. Each item has:
  - a stable `key`;
  - `group`, `title` and `status` (`done`, `active`, `waiting`, `blocked` or
    `cancelled`);
  - optional `evidence` and `remaining`;
  - an optional `next` with `action` and `owner` (`agent`, `user` or a conversation
    number);
  - optional `verified` checks (`code`, `tests`, `build`, `package`, `deploy`,
    `device`, `capture`, `review`). Each check stays separate: passing one does not
    complete the others.

  The server routes the call to `agents.work_report`, authenticated by the
  conversation's agent token like the other `agents.*` operations.
- **Merge.** The daemon merges a call into the conversation's ledger (`WorkReport.cpp`):
  - an item upserts by key;
  - items the call does not mention stay as they were;
  - an item leaves the open set only as `done` or `cancelled`. Closing it removes
    its `next` and `remaining` unless the same call reports them, so a finished item
    never shows a stale next step;
  - each item records `created_turn` and `updated_turn`, from which the app derives
    New and Updated.

  A call is rejected as a whole, with an error that says what to fix, when it has:
  - an unknown status, owner or check;
  - an invalid or repeated key;
  - a new item without a title, group or status;
  - a `done` item with neither evidence nor a verified check.
- **Bounds and privacy.** Every text field is reduced to one line and redacted with the
  transcript's redactions (`sanitizeCloudText`) before it is stored. It is then capped:

  | Field | Cap |
  | --- | --- |
  | Title | 200 |
  | Group | 80 |
  | Evidence | 1,000 |
  | Remaining | 600 |
  | Next action | 300 |

  A ledger holds at most 200 items and 160 KiB of JSON, so its event, and the
  `turn.completed` that repeats it, stay under the journal's 256 KiB event limit.
  Beyond either bound, the oldest closed items leave first; open work never leaves
  silently, and a call that would need it is rejected. The tool
  description tells the agent never to include secrets, credentials or file contents.
- **Storage.** `work_reports` holds one row per conversation generation, with the
  current ledger and its version. Retention may drop old events, so the ledger is not
  rebuilt from them. A store never replaces a newer version.

  The row is part of the generation's history:
  - a fork copies it;
  - deletion removes it with the other per-generation state;
  - an abandoned fork's purge removes it.
- **Publication (T-129).** Accepted calls save the durable ledger and return its
  reconciliation summary to the agent; they do not publish a transcript card.
  Further tool calls and work may follow. `turn.completed` carries the latest
  current-request projection only if the ledger belongs to that exact turn.
  This includes interrupted/failed terminal statuses without representing them
  as success. Recovery of an abandoned turn records an interrupted end with its
  same-turn snapshot. A provider stop without a terminal row leaves data pending;
  it is never attached to a later turn. No timer infers completion.
  - Terminal snapshots remain self-contained across history pages and redacted
    on cloud projection. Old `work_report.updated` history is still readable at
    its matching end row, but never creates a running card.
  - Accepted direct input still publishes T-126's scope refresh for the Report
    pane. Both this refresh and `session.work_report.read` use only the latest
    matching terminal snapshot in `replay_events`, filtered by the durable current
    request marker. Terminal rows survive transport acknowledgement and detail
    retention, so no duplicate snapshot table is needed. Opening/reopening the
    pane before the first published snapshot shows no report. Pending edits remain
    internal to tool reconciliation; even a pending completion cannot remove a
    previously published unresolved item. A no-report turn leaves the pane's last
    published snapshot with its original turn identity, never an invented new one.
    Legacy mid-turn `work_report.updated` events cannot refresh the pane. Terminal
    cards and pane reads retain failed/stopped status even if all items are done.
  - Failure to persist returns an error. Success acknowledges persistence, not
    that a card is already visible or the turn finished.
- **Guidance.**
  - When a session has the faifocode_agents server (Claude, Codex and Cursor), the
    response guidance replaces the matrix: the agent records the turn's work with
    `work_report` and ends with a short summary, without repeating the report as a
    table. The audit rules are unchanged: carry unfinished work, reflect scope changes,
    never invent success, and keep working rather than stopping.
  - When the tool is unavailable or fails, the agent ends with the matrix as before. A
    session without the server keeps the old guidance unchanged.
  - Agent-started turns neither add a matrix nor call `work_report` (ADR 0027).
  - **Team members (2026-12-29).** Only a team's leader and conversations outside a team
    keep a report. A developer's or reviewer's tasks are already on the team board, and a
    second record of them went out of date. Those two roles are not offered `work_report`
    or `work_report_read`, and the daemon refuses both with `role_forbidden`. They end with
    a short summary, with no matrix. Their Report tab is empty, also when the conversation
    had a report before it joined the team; the stored ledger is kept and shows again if
    the conversation leaves the team.
- **App.** The app renders the turn's last report as a card at the end of the turn and
  shows the whole ledger in the Report document tab. It computes every count and the
  progress itself.
  - The header's Work report button and the card's footer open the tab. There is one
    Report tab, and it follows the selected conversation.
  - The tab reads the stored ledger with `session.work_report.read` and then applies
    the conversation's `work_report.updated` events. An older ledger version never
    replaces a newer one, so a slow read cannot undo a live update.
  - While a turn runs, retain its ordinary activity line. Terminal snapshot
    delivery refreshes the Report pane and end-of-turn card, even if no report
    event preceded it. No mid-turn report replaces the activity line.
- **Reading the agent ledger.** `work_report_read` uses the calling conversation's agent
  credential to read its current request projection: outstanding items and items closed
  in the current direct-user request. It returns a page of stable keys, titles, groups,
  statuses and update turns, including `next_offset` when needed. The default page is
  20 items, capped at 30. A `key` returns that visible item with its stored evidence and
  next action. The read preserves the ledger version and publishes no transcript or
  Report tab update. It includes the caller's pending tool updates while Desktop continues
  to use terminal snapshots.
- **Reconciling a long conversation.** Before the read tool, after many turns
  and compactions the agent forgot keys: it reported the same work again under new
  keys and never closed items from early turns (a team leader had 41 open items of 74 at
  turn 156, eight of them untouched since turn 2). Therefore:
  - The tool's answer lists every open item (key, status, title capped at 120 characters,
    `updated_turn`), newest first, at most 100, with a `reconcile` instruction. An open
    item no call changed for 20 turns (`staleTurns`) is marked `stale`, and `stale` counts
    them. The response guidance asks the agent to close finished or obsolete items, confirm
    or close stale ones and never add a new key for listed work; a team task's key is its
    task id.
  - An item may carry `replaces: [keys]`: the same work reported earlier under another key.
    Each replaced item gets `replaced_by`: an open one also becomes `cancelled`, a done one
    keeps its status and evidence. A replaced item is a duplicate: the answer's counts, the
    card and the exported matrix skip it, and it leaves first when the ledger is trimmed. A
    key the report does not have, or one the same call also reports, is refused in words.
  - The card shows a stale item muted with "No update for N turns", and a stale item whose
    next step is the user's does not make the report "Needs you".
- **Finished history.** Listing only open items was not enough: a leader at turn 204 had 77
  items, 45 of them done. Done items never leave before the ledger's limits, the agent
  re-sent them each reconciliation, and when it re-keyed team work by task id it added done
  work again under the new key (`t35-ios-name-sweep` and `t-35`), which `replaces` could not
  merge. Therefore:
  - An item records `closed_turn` when it becomes done or cancelled, keeps it while it stays
    closed (rewording does not move it) and drops it when reopened.
  - The answer also lists up to 50 done items (`done_items`: key and title), most recently
    finished first, and `reconcile` asks the agent not to send them again unless their
    result changed and to merge duplicates, done ones included, with `replaces`.
  - In each group the card folds closed items finished 20 or more turns ago under
    "Finished earlier (N)", beside the group's open and recent items; a group with nothing
    recent shows its history unfolded. An item closed before `closed_turn` existed dates
    from its `created_turn`. Items changed in the card's turn never fold.

## Consequences

- The project version moves to 0.1.52 for this daemon change. An older desktop ignores
  `work_report.updated`. An older daemon does not offer the tool, so its sessions keep
  the matrix.
- The markdown matrix remains the fallback and the export format.
- Plans (#198) are separate. A plan owns tasks, dependencies and continuation; the
  report is the end-of-turn record and may reference plan tasks by key.

## Alternatives considered

- **Parse the markdown matrix.** Rejected: rows have no stable identity, and a parser
  would encode the agent's formatting quirks.
- **Rebuild the ledger from events.** Rejected: retention may drop the events that hold
  long-lived items.
- **Let the agent send counts.** Rejected: the counts must always match the items, so
  the app computes them.

## Request-scoped presentation (T-126)

The durable ledger remains the internal audit and stable-key merge source. Current report
counts, tool responses, the Report pane and copied text show all outstanding items
plus items closed during the current direct-user request, never lifetime totals.
An outstanding item carried from an earlier request and completed now belongs to
the current request. Rewording an already completed item does not move it into a
new request; reopening and completing it does.
The pane applies this filter to the last terminal snapshot, not to pending ledger
edits; tool responses continue to reconcile the pending ledger immediately.

Acceptance of a direct `user.message` or successful direct `turn.steered` stores
its event cursor as `request_id` in the same journal transaction. Steers in the
same turn therefore have distinct boundaries. Agent-origin messages, scheduled
inputs, provider continuations and failed steers do not reset it. The marker
survives restart and journal retention; forks copy the ledger and the next direct
input starts their own scope. No user text is interpreted to guess a boundary.

Closing records `closed_request`; historical closed items remain stored but are
hidden from current counts. Existing ledgers without request metadata show only
closed items from their recorded latest report turn until the next direct input
establishes the durable boundary. Legacy transcript snapshots retain their
historical rendering; new snapshots retain full audit data with request metadata
and render only the matching scope. No journal migration or user-data rewrite is
required.

After accepted input commits, SessionHost projects the last terminal snapshot into the new scope through
`work_report.updated`, the existing live Report-pane delivery path. This refresh
does not depend on another agent tool call. Its `scope_only` marker keeps it out
of transcript end-row fallback, so a later turn with no report cannot promote an
old ledger. Rejected acceptance emits no scope
refresh; the cursor marker prevents agent-origin events from refreshing scope.
