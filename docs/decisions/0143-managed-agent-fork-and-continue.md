# 0143: A managed agent can fork its owner, continue an earlier child, and work in its own worktree

Status: proposed
Date: 2026-12-16

Amends [ADR 0127](0127-daemon-background-tasks.md) §2 (the managed-agent `execution` object and
"each agent job owns a separate managed child session") and §9 (forked context, isolation and
named-agent messaging "have no one-to-one mapping"). Builds on
[ADR 0016](0016-conversation-fork.md) (conversation fork) and
[ADR 0010](0010-conversation-owned-worktrees.md) (conversation-owned worktrees).

## Context

Since ADR 0127, native Claude `Agent`, `Task` and `Workflow` are blocked, and every provider
delegates through `background_task_start` with `kind=agent`. Each such job creates an empty
conversation (`ManagedTaskBridge::createChild` → `createMemberConversation`) and sends it the
prompt. That is the only way to delegate, so an agent cannot:

- give a child what it already knows, except by restating it in the prompt;
- send more work to a child that has finished, with the registry tracking it;
- give parallel children their own checkouts. The spec has only `cwd`, so children that write
  share the owner's checkout unless the prompt tells them otherwise.

A recent release review showed the cost. A conversation with about 174,000 tokens of context
started five review children, one per area, and read their reports. It then started four fix
children for four of the same areas. Each fix child started empty and reread code that the
review child for its area had already read. The review children were still there, idle, with
that context.

The desktop lists these children as ordinary conversations, flat among the repository's
conversations. Their link to the owner exists only in the task registry (`parent_task_id`,
`task.child_linked`), not in the session catalog.

Claude Code's own delegation has three modes:

- **fresh**: a new agent with an empty context;
- **fork**: the child inherits the parent's history, system prompt, tools, model and effort,
  and receives only a directive;
- **continue**: more work for an agent spawned earlier, with its context intact.

A fork may not spawn agents, reports once, and opens by restating its task. A worktree option
gives a child its own checkout, and tells a fork that the paths it inherited belong to the
parent's checkout.

### Measurement

A spike measured whether a forked Claude child reuses its owner's prompt cache. It used the
Claude Agent SDK 0.3.322 that the sidecar pins, with the sidecar's query options:

- the `claude_code` preset system prompt with an appended block;
- the native background tools disabled;
- an in-process MCP server standing in for `faifocode_agents`.

It ran once on Claude Haiku 5.5. The owner read about 60,000 tokens of repository documents,
then called a stand-in `background_task_start` twice in one message. Each call ran
`forkSession` on the owner while the owner's turn was still in that tool call, as the daemon
would. Each child then resumed its fork with one directive and made one request.

| Session | Cache read | Cache write | Input |
| --- | ---: | ---: | ---: |
| Owner, the request that made the two calls | 79,415 | 14,671 | 94,088 |
| Fork A, taken during the owner's tool call, same checkout | 94,086 | 1,155 | 95,243 |
| Fork B, sibling of A | 94,086 | 1,155 | 95,243 |
| Fork A′, taken during the tool call, another worktree of the repository | 94,086 | 1,548 | 95,636 |
| Fork taken after the owner's turn ended | 94,357 | 1,163 | 95,522 |
| Fresh child, same checkout (today's `kind=agent`) | 22,550 | 12,053 | 34,605 |
| Fresh child, another worktree | 22,550 | 12,303 | 34,855 |

What it showed:

1. **A fork reads its owner's cached prefix.** The prefix it reuses ends at the owner's last
   request before the message that started it. A fork writes only its own tail: the directive
   and the SDK's attachments, about 1,200 tokens.
2. **Another worktree keeps the cache.** The SDK sends the working directory, Git state and
   platform as an `environment` attachment at the end of the request, not in the system prompt.
   Resuming in another directory only needs the transcript copied into that directory's project
   folder, which the sidecar already does (`ensureResumable`).
3. **The spawning call is dropped.** On resume the SDK drops the owner's unresolved `tool_use`
   blocks, so the child continues from the owner's last resolved tool result. Nothing has to
   be synthesized. The child does not see the call that started it, or its siblings.
4. **Siblings do not share their tails.** Each sibling writes its own tail, which costs little.
   Starting siblings in one message does not add cache reuse.
5. **A fresh child shares only the tool definitions and the static system prompt** (22,550
   tokens). It writes about 12,000 tokens of opening context, and then reads files again.

The cost compares as follows. This uses the published multipliers for a 5-minute cache: a read
is 0.1 of the input price and a write is 1.25. Expressed in input tokens:

- **First request:** a fork costs about 10,900 and a fresh child about 17,300. A fresh child
  that needs what the owner read pays about 74,000 more to read it again.
- **Later requests:** a fork carries everything it inherited. Each request costs about **0.1 ×
  the inherited tokens the child does not need** more than a fresh child would.

Forking a 174,000-token owner for a fix that needs 40,000 of those tokens adds about 13,000 per
request, or about 670,000 over 50 requests. Reading those 40,000 tokens fresh costs about
50,000. Fork is cheap to start but not always cheap to run. Continuing the child that already
holds the right, smaller context is cheaper than both.

Not measured: Codex `thread/fork`, the cache lifetime, repeated runs, or the larger models.
The proposed status holds until a rerun on the default Claude model and a Codex measurement
confirm the table.

## Decision

### 1. Three modes of delegation

`kind=agent` keeps its tool and gains the following.

- **`execution_spec.context: "fresh" | "fork"`**, default `fresh` (today's behavior).
  - A fork takes the owner's provider, model and effort. Supplying any of them with `fork` is
    `invalid_request`: a different model cannot reuse the cache, and the fork is a copy, not
    a new configuration.
  - `prompt` is the directive.
  - An accepted fork with at least 150,000 reported inherited tokens also returns
    `context_warning`. This is advisory and suggests a fresh or continued child for long work.
- **`execution_spec.isolation: "none" | "worktree"`**, default `none` (§3).
- **A new tool, `background_task_continue`** (IPC `session.task.continue`). It takes
  `client_request_id`, `task_id`, `prompt`, `timeout_ms` and optional `on_completion`, and
  starts a new agent job on the child of an earlier one.
  - The earlier job must belong to the caller's current owner generation, be `kind=agent` and
    be terminal.
  - Its child conversation must still exist at the same generation, be idle, and not be
    archived or a verified-cleanup child.
  - The new record has its own `task_id`, the same `child_session_id` and
    `continues_task_id`. Idempotency, completion delivery, Stop and timeout are those of any
    agent job.
  - A user may have spoken in the child meanwhile. It is an ordinary conversation, and the new
    turn sees that.

ADR 0127 §2 is amended: a child conversation may be linked to a sequence of agent jobs, with at
most one of them nonterminal at a time. The request fingerprint includes `context`,
`isolation` and, for a continue, `task_id`.

The agent IPC handshake advertises
`managed_agent: {contexts: ["fresh","fork"], isolation: ["none","worktree"], continue: true}`.
The MCP bridge shows the new fields and the new tool only when the Engine advertises them, as
it does for `grace_v1`. Older Engines keep today's schema.

### 2. Fork

- **Snapshot.** At acceptance, the daemon forks the owner's native thread through the
  `session.fork` path of ADR 0016. The snapshot is the owner as it was when it delegated; a
  fork does not see the owner's later turns.
- **Copy and title.** The journal history is copied as in ADR 0016. The child's title is the
  job title, not "<title> (fork)".
- **Refusals.** An owner without a native thread is refused with `nothing_to_fork`. A provider
  without `threadFork` (today Cursor and Copilot) is refused with
  `unsupported_provider_operation`. The agent then decides whether a fresh child is worth it.
  The daemon never falls back silently.
- **First turn.** The child's first turn is the directive inside a `[FaifoCode fork]` block.
  The block says:
  - it is a fork of `#N`, and the history above is the owner's;
  - it does not see the call that started it, or other forks;
  - it does only the directive and stays in scope, noting in one sentence anything outside it;
  - it does not start agent jobs;
  - it reports once: the first line restates the task, and the report lists commits and
    changed paths.

  The child's own conversation context (its number) follows. Both are at the end of the
  request, so neither affects the inherited prefix.
- **Waiting for a slot.** A fork queued for an execution slot longer than the owner's cache
  lifetime (ADR 0139) loses the benefit, and the owner's prefix is written again. The daemon
  does not re-fork at slot time, because that would change what the child knows. The job
  records `cache_cold_at_start`, so the cost shows.

### 3. Worktree isolation

- **Creation.** `isolation: "worktree"` makes a worktree of the owner's repository at the
  commit the owner's checkout is on, on a new branch `agent/<slug>-<short task id>`. The slug
  comes from the job title. The child conversation is created in it and owns it (ADR 0010).
  The owner's uncommitted changes are not carried over; the first turn says so.
- **Fork in a worktree.** The first turn adds that inherited paths refer to the owner's
  checkout, that the child should translate them to its own root, and that it should reread a
  file before editing it.
- **End of the job.** The daemon removes the worktree and its branch when the child's
  conversation ends the job with no commit and a clean tree. Otherwise the job result carries
  `worktree: {path, branch, head_commit}`, and the worktree stays with its conversation.
  A continue keeps the child's worktree.
- **Shared checkout.** A write-capable `isolation: "none"` start is still accepted while
  another write-capable agent child of the same owner is live in the same checkout. Its reply
  carries `shared_checkout: true`, and the instructions tell the agent what that means.

### 4. Depth

- A fork may not start agent jobs. `process` and `github` jobs stay allowed.
- A fresh child may start agent jobs one level down: owner, child, grandchild. A deeper start
  is refused with `agent_depth_exceeded`.
- A developer of a team (ADR 0114) starts and continues no agent jobs, fresh or fork; the
  start is refused with `team_role_refused` (2026-12-21). Work it would delegate is a task the
  leader splits on the board, where the team reviews it. Its `process` and `github` jobs stay
  allowed, and the leader and reviewers keep agent jobs.
- Existing quotas and admission limits are unchanged.

### 5. Guidance

`background_tools::instructions()` replaces "fork… have no direct equivalent" with this rule:

| When | Use |
| --- | --- |
| A finished child already holds the context the next work needs (fix what a review found in its area) | `background_task_continue` on that child |
| The work needs most of what this conversation has read or decided, or is short, and this conversation is well below its compact window | `context: "fork"` |
| Otherwise | `context: "fresh"`, with a self-contained prompt: the goal, what is known or ruled out, file paths, and what is out of scope |
| Two or more children will write | `isolation: "worktree"` for each |

It also says:

- Each inherited token the child does not need costs again on every one of its requests.
- A fork's prompt is a directive: the scope, what is out, and what other children handle. It
  does not restate background the child inherits.
- Do not read a running child's output, and do not predict its result.

A fork's start reply carries `inherited_tokens` (the owner's last reported context size), so
the agent sees the size it hands on.

### 6. Nested display

- **Catalog.** Session catalog rows gain
  `spawned_by: {session_id, task_id, context: "fresh" | "fork", depth}`. It is set when the
  child is created and never changes. Owner rows gain `live_children` beside
  `background_task_summary`. Clients that do not know these fields ignore them.
- **Paired devices.** The sealed session metadata (ADR 0113) of a conversation an agent job
  started gains `spawnedBy: {sessionId}`, the id the device's own list uses for the owner.
  A conversation a user opened has no such field. It carries no task, context or path, and it
  is inside the existing ciphertext, so the relay learns nothing new. It is read from the
  journal at each heartbeat, so conversations started before this field have it too. A device
  nests as the sidebar does: a child whose owner it does not list in the same repository is
  listed at the top level.
- **Sidebar.** A child is listed under its owner's row, along the same tree guide team folders
  use, up to two levels. Deeper descendants are listed at the second level.
  - An owner with live children shows their count.
  - Its children collapse once all are terminal. The expanded state is kept per owner.
  - A child whose owner is gone, or listed under another repository, is listed at the top
    level.
  - A team member's children are listed under that member inside its team folder.
  - Rows use kit widgets and tokens only (#402).
- **Transcript.**
  - The owner's card for a start or continue names the child, its state and an Open action.
  - A fork begins with the ADR 0016 notice, "Forked from #N at turn T", and its inherited
    history is folded into one row. A fresh child begins with "Started by #N".
  - A continued turn begins with "Continued by #N".

## Consequences

- Review-then-fix can continue the reviewing child: no rereading, and a context sized to the
  area.
- A fork starts at a fraction of a fresh child's first-request cost. Used on a large owner for
  long work, it costs more over the job. The guidance, `inherited_tokens` and
  `cache_cold_at_start` make that visible, but do not prevent it.
- Each fork copies the owner's journal history (ADR 0016), so journal size grows per fork.
- Parallel writers get separate worktrees, and unchanged ones are removed by themselves.
- Cursor and Copilot owners can only start fresh children until their providers can fork.
- Tests use fake providers and fake forks. The measurement above is an opt-in spike that spends
  provider quota and is not part of any suite.

## Alternatives considered

- **Synthesize tool results as Claude Code does,** so the child sees the call that started it.
  The SDK already drops the unresolved call on resume, and the cache is kept without it. Doing
  this would mean writing provider transcript files ourselves.
- **Fork when the child gets a slot.** The cache would be warmer after a long queue, but the
  child would see owner turns that happened after the delegation.
- **Continue through `agents_send`.** That works today, but the registry does not track it: no
  completion wake, no timeout, no Stop, and no ownership check.
- **Make fork the default,** as Claude Code's guidance leans. The measurement shows a fork of a
  large owner costs more than a fresh child for long work. `fresh` stays the default, and the
  choice is explicit.
- **One shared worktree for sibling writers.** Siblings would overwrite each other's work, as
  with the owner's checkout.

## Implementation sequence

1. `background_task_continue`, the guidance of §5 and the handshake fields.
   Implemented. The handshake advertised only what was built,
   `managed_agent: {contexts: ["fresh"], isolation: ["none"], continue: true}`, until phase 2
   added `fork` and `worktree` to the lists.
   - A continue runs under the child's own provider, model, effort and working directory. It
     names no configuration; any other field is `invalid_request`. The child's permission mode
     may not be broader than the caller's (read-only, ask, full), or the continue is
     `permission_denied`.
   - A continue's request fingerprint is its own canonical request plus
     `"operation": "continue"`, so a start and a continue never share a key.
   - New error codes: `invalid_state` (the earlier job is still running), `child_busy` (the
     child is mid-turn, awaits an approval, or another job already names it) and
     `child_unavailable` (the child was deleted, archived, cleaned up or retired). A child that
     becomes busy or goes away between the reply and the launch fails the new job as
     `spawn_failed`, never launched.
   - The registry's child table drops its uniqueness on `child_session_id`; an Engine opening an
     older registry rebuilds the table once and keeps every link. The newest link names the
     job a child is running. An older Engine opening a registry that holds continuations reads
     the first link, so its notices for a continued child name the earlier job.
   - Review turns deny `background_task_continue` with start and stop.
2. `context: "fork"`, `isolation: "worktree"` and the depth rules. Implemented. The handshake
   is `managed_agent: {contexts: ["fresh", "fork"], isolation: ["none", "worktree"],
   continue: true}`; the MCP bridge lists `context` and `isolation` in the agent spec only when
   the Engine advertises them.
   - The child's session id is reserved when the job is accepted. Its origin is recorded then
     too, before the child exists: `{owner session and generation, task, context, depth}`,
     written once. A fork is made at acceptance through the same provider `thread/fork` path
     as a user's fork; its title is the job's title. A job that reaches its slot first waits
     for it. After a restart, a fork or worktree that was not made fails the job.
   - A worktree is made at acceptance on the Engine's Git thread: branch
     `agent/<title slug>-<first 8 of the task id>` at the HEAD of the job's `cwd`, checked out
     beside the repository as `<repository>-agent-<slug>-<short id>`. When the job ends, a
     checkout that is clean and still at its base is removed with its branch (never forced);
     any other is kept, and the job's result carries `worktree: {path, branch, head_commit}`.
     A job that ends before its child starts discards an unused fork and a clean checkout.
     A continue of a child whose checkout was removed is `child_unavailable`.
   - The child's first turn starts with a `[FaifoCode fork]` or `[FaifoCode worktree]` block
     before the prompt, saying what it is, where it works and, for a fork, that it starts no
     agent jobs and reports once.
   - New error codes: `agent_depth_exceeded` (the owner is a fork, or already two levels deep;
     for starts and continues alike), `nothing_to_fork` (the owner has no provider history
     yet), `unsupported_provider_operation` (its provider cannot fork), and `fork_failed` and
     `worktree_failed` as the `spawn_failed` error of a job whose fork or checkout could not be
     made. A fork that names a provider, model or effort, and `runs_on` with a fork or a
     worktree, are `invalid_request`.
   - A fork's start reply carries `inherited_tokens`; a writer sharing the owner's checkout
     with another live writing agent job, `shared_checkout: true`. A fork's job records
     `cache_cold_at_start` when it waited past the owner's cache lifetime (five minutes, an
     hour with the one-hour TTL, or 30 minutes for Codex).
   - The spelled-out defaults (`context: "fresh"`, `isolation: "none"`) leave a request's
     fingerprint as it was before the fields existed.
3. Catalog fields and the nested sidebar and transcript. Implemented, except the owner's card:
   the owner's transcript does not show its managed tool calls, so the child's state and its
   Open action stay in the sidebar and the background jobs panel.
   - Catalog rows carry `spawned_by` and `live_children` as in §6; the snapshot summary
     counts `live_children` beside the live jobs.
   - The sidebar lists children under their owner with a label, "Running agents (n)" or
     "Agents (n)", whose fold is kept per owner conversation in the desktop's settings.
     While filtering, a matching child is shown with every owner above it.
   - The child's transcript says "Started by @agent/N" or "Continued by @agent/N"; a fork's
     inherited history is the one "Forked from" notice of ADR 0016.
4. Before this becomes accepted: rerun the measurement on the default Claude model and measure
   Codex `thread/fork`.
