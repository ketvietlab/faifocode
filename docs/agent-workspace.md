# Agent Workspace runtime

History loading and scroll preservation: [chat pagination](chat-pagination.md).

Desktop transcript body, outgoing bubbles and composer share the mobile design-system
body leading (`contracts/mobile-design-system-v1.json`): 1.45 times the configured
body font size. Native iOS renders assistant markdown at 1.46 (Inter 16 pt, natural
1.21 em plus 4 pt spacing) and outgoing bubbles at 1.50 (Inter 15 pt plus 4.28 pt).
Heading and code-block leading retain their own typography.

Outgoing bubbles stop at 80% of the reading column. Messages longer than 20
rendered lines start collapsed with Show more/Show less; the full source remains
available to copy. The composer keeps Stop visible during an active turn and
Send visible beside it, disabled until text or an attachment is present. An
image alone can steer the current turn: the daemon validates and journals the
image before passing it to the provider. Waiting-for-input conversations use a
pause-circle status icon, matching the mobile clients.

Composer line-height formatting opens an edit block only when a paragraph needs
updating. QML schedules formatting and draft persistence only when the plain text
changes; formatting-only notifications must not restart the zero-delay timer.
Font changes still reformat the document, and formatting joins the text edit's
undo step. The idle composer regression verifies that document notifications settle.

## Remote machines

**One window for every machine.** In the app one window and one sidebar hold this
computer and every machine that Connections lists
([decision](decisions/2026-12-30-one-window-for-every-machine.md)). The sidebar has one
section for each machine, and there is no machine dropdown. A Linux machine reached over SSH
gets its own workbench in that window once it connects; opening one of its rows brings the
workbench in front (`MachineWindows` and `DesktopWindow`, apps/desktop/src/app). New Window
opens another window on this computer; a machine's workbench lives in one window, and the
others say so under its heading. A machine's workbench is `MainWindow` with a
`WindowMachine`: its Agent Workspace is the same view over an
`AgentSessionManager` whose `CodexAppServer` shares the SSH backend's
`DaemonClient` (never starting, upgrading or stopping that daemon), with
`setRemoteHost(true)`, so worktree paths stay lexical and the daemon decides
whether a worktree exists. Its sidebar lists the machine's `workspace.list`
repositories and the conversations of that daemon, grouped as on This Mac; no
path is resolved on This Mac. Add repository (and Open Folder) asks for the
absolute path of a checkout's root on the machine and sends `workspace.register`
to its daemon, which checks it; the window then lists and opens it, and lists
again whenever it becomes active, since a registration sends no notice. Skills
come only from the machine, never from This Mac's skill folders. The title, the
provider setup guides and the empty state name the machine. The header's Git | Editor | Chat switch works there: Git View needs
`git/1` and Editor View the daemon's file operations, and an older daemon asks to
update FaifoEngine. Files list and change the machine's checkout through its
daemon's `fs.*` operations and open files in editor tabs that save back there
(ADR 0144 phase 3; up to 16 MiB). Images open there and in the transcript, and file and
diff links open the machine's files, never this computer's. Search, Replace All and Quick
Open work on the machine's checkout through its daemon's `search.*` operations; without
`search/1` they ask to update FaifoEngine. Terminals run on the machine (`pty/1`), and
Atlas shows the machine's bundles from private copies, also from a link in the
transcript (`fs.bundles/1`). Image attachments work there; see "Images on a Linux
machine" under the composer's rules below.

Schedules and Pull requests in that window belong to the machine. The Schedules
window and the composer's scheduled send use the machine's daemon, so This Mac's
schedules never appear there. The Schedules window names the machine; when its time
zone differs from This Mac's (or an older daemon does not say its own), it names both zones
and every time carries its offset on that date, such as `08:00 (GMT+9)`. A scheduled
send whose time has already passed in the chosen zone, by either computer's clock, is
refused and the draft stays in the composer. Pull requests are read by
the machine's daemon with the machine's own GitHub CLI and sign-in, never This
Mac's: when `gh` is missing or signed out there, the pane says so and names the
machine. After a lost connection both keep the last state, read-only, with
"… is not connected."; a conversation that moves to another worktree starts its
pull requests over; an older daemon shows "Update FaifoEngine on this machine."
The Attention board still follows only This Mac's pull requests.

A machine's section and workbench go when Connections no longer lists it, before its
backend is deleted, after its unsaved files are settled. A machine reached only through the
hosted service has a section but no workbench: its conversations open in this computer's
workbench. Without the registry (tests) a pick still binds the window as below.

**Teams on a machine.** A machine's workbench's `TeamDirectory` uses the machine's
`DaemonClient` (`MainWindow::windowDaemon()`), so the sidebar's team folders, the
team page, New team, members, tasks, decisions, planning and `team.*` events are
that daemon's. A team never shows in another machine's window. Repository paths
are compared as text, never resolved on This Mac, and unsent decision answers are
kept per machine. While the machine is away its teams stay as last known and
read-only, with the reason on the page; opening a member, a task or older updates
still works. A daemon without `teams/1` shows **New team…** disabled with "Update
FaifoEngine on this machine."; one without `teams.planning/1` says the same on the
team page. The page's Pull requests are the ones the machine's daemon reads with the
machine's `gh`; when that is signed out, a team's pane shows only its last known
status and does not say why. Archiving selected teams asks the machine's daemon to remove the
worktrees of their done tasks (`team.delete` with `remove_worktrees`). Every other
worktree stays: those of tasks that are not done, the members' own, and any with
changes; the confirmation says so. A change confirmed after the machine went away
is refused, not kept for when it is back, and an answer that arrives after the
window closed is dropped.

ADR 0119 "Binding to the selected machine". The window keeps one
`MachineSelection` (`apps/desktop/src/machine`): This Mac's
`DaemonMachineBackend` under `local`, and the backend Connections registers for
each Linux machine. This Mac keeps the existing Agent Workspace and sidebar.
Every hosted-service machine has its own sidebar section, filled by its own
`MachineCatalog` (`RelayMachines`, apps/desktop/src/app). Opening one of its
rows binds the window's `MachineCatalog` to that machine's backend and
shows `MachineWorkspaceView`; neither reads a transport, so the SSH and hosted-service
routes share every line of UI code. Every way into the Agent Workspace (the
activity bar, View > Agent Workspace, the compact window) shows the selected
machine's. A picked machine with no backend yet opens Connections with an empty
sidebar, never This Mac's lists, and its workspace shows once Connections
registers the backend. Backends deliver live events in the local session.event
shape on every route (`session_id`, `cursor`, `payload {event_type, data}`);
transcript windows carry `event_type` and the data as `payload`.
`remote::windowEvent()` reads both, so the UI reads one shape.

- **Sidebar.** `listRepositories` and `listConversations` are read together and
  replace the lists at once. Rows are keyed by repository id and session id;
  a row's `path` is the worktree id, never resolved on This Mac. A remote row's
  context menu and rename, and the conversation header's "…" button, use
  `MachineConversationActions`: Rename…, Fork and Archive through the
  machine's backend, each disabled with `MachineBackend::unsupportedReason()`
  as its tooltip where the route does not carry it (ADR 0119, "Parity of
  conversation operations"). A fork opens once the machine lists it, if the
  reader is still where they asked from (the forked conversation, another
  row's menu or the new-conversation composer); opening another conversation,
  starting a new one, or the machine going away or being destroyed drops it,
  and a failed or expired fork leaves nothing waiting. A command the hosted service
  queued shows "Fork sent. Waiting for the machine…" (or Rename, Archive) in
  the status line of the conversation that sent it until the host answers. A
  failure shows in the composer's status line.
- **Repository grain.** The daemon's `workspace.list` names each checkout's
  `repository_path` (read from a linked worktree's `.git` file and `commondir`,
  without running Git), and the local and SSH adapter groups checkouts under it
  with their `worktrees`, as the hosted service groups by repository id. A repository
  therefore appears once on every route.
- **Conversation binding.** A `MachineConversationSession` keeps the backend it
  was opened with; turns, steer, stop and approval answers go to that machine
  even after another machine is opened. Each machine keeps the conversation it last
  showed, so switching back restores it. Answers from a machine that is no
  longer bound are dropped.
- **Connection states.** Connecting and Offline show no list and the banner
  shows the reason. Reconnecting keeps the last lists read-only, the
  transcript stays readable from its cache, and the composer and approval
  buttons are disabled with "Reconnecting…" and the reason. The return to
  Connected lists again and reloads the transcript window and pending
  approvals on its own.
- **Worktree picker.** A new conversation picks a worktree of the selected
  machine and starts with `MachineBackend::createSession`. Worktrees the hosted service
  still verifies (`pending`) are listed as "verifying…" and cannot be chosen;
  `catalogChanged()` lists again and fills them in.
- **Approvals and questions.** Cards answer through the conversation's machine;
  an answer that fails marks the card expired. A question card answers every
  question of the request at once (single or multiple options, a custom or
  secret answer), as the daemon refuses a partial answer. An approval card shows
  what This Mac's card shows (below), from the same `ApprovalDetails`. The cards
  take at most half of the view and scroll, with the buttons at the end.
- **Following a conversation.** Deselecting a conversation, switching machines
  or closing the view calls `MachineBackend::conversationClosed()`. After a
  reconnect the listing says whether its turn still runs. A conversation outside
  every listed repository is listed under its own worktree.
- **Transcript.** The newest window opens the conversation. Scrolling to the
  top, or "Show earlier messages", reads the page before the oldest cached
  event with `transcriptPage`, one at a time, and keeps the reader's place.
  `remote::resolveLargeEvents()` reads each `large_event` reference fragment by
  fragment first, so a page is added whole or not at all; a failed read shows
  its error and scrolling up retries. Live events wait while a window loads
  and then follow it, and a live item sent as a `large_event` reference is
  read the same way before the events after it apply. A reader looking at
  older rows keeps their place; one at the newest row follows new rows. The
  rows are rebuilt from every kept
  event, so a turn split across pages reads as one. They render through This
  Mac's `AgentWorkspaceView` in transcript-only mode (`MachineRichTranscript`,
  faifocode#598): the same Markdown, tool, diff and changed-file rows, with the
  machine view's own composer and cards; file actions that need this Mac's disk
  say why they are unavailable (ADR 0119, "Rich renderer").
  Attach is shown disabled with its reason.
- **Held and queued writes.** A route may hold a request while it is
  Connecting or Reconnecting (up to 15 minutes on the hosted service); the composer then
  says it waits for the machine instead of looking hung. A hosted-service write may
  answer `{"status": "queued", "command_id"}` with no result: the composer
  shows it as sent and waiting for the host, and the outcome (the new
  conversation, or an expired card) is applied on
  `MachineBackend::commandCompleted()`, which moved to the interface so the UI
  needs no hosted-service type.
- **Registration.** The window's slot for `RemoteControlView::machinesChanged`
  (`MainWindowRemote.cpp`) calls `MachineSelection::syncBackends()` with
  `LinuxMachinesSection::machineBackend(id)`: the SSH backend, or the hosted service's
  while it is the row's route. Each listed id with a backend is registered or
  replaced (a replacement for the selected machine rebinds every view); a listed
  machine without one stays selectable and shows as not connected; a machine no
  longer listed is forgotten, and if it was selected the window returns to This
  Mac.

Tests: `tests/MachineCompositionTest.cpp`, `tests/MachineConversationTest.cpp`
and `tests/MachineTranscriptPagingTest.cpp` against `tests/FakeMachineBackend.h`; `tests/MachineWindowTest.cpp` on
`MainWindow`, with Connections over a fake SSH daemon.

## Context compaction

`contextCompaction` item start/completion events update one lifecycle row and the
conversation status. The active status remains `Compacting context...` until all
active compaction items finish; reasoning updates do not overwrite it. Completion
keeps the row as `Context compacted` and does not mark the turn idle prematurely.
Interrupted or disconnected operations are not presented as successful compaction.
Daemon live events and retained windows use the same compaction item id. Restoring or
refreshing a window reconciles current-turn compactions, including completions received
while another conversation was selected. Later reasoning cannot revive a completed
compaction status, and refreshing a still-running compaction preserves its status.

`/compact`, typed alone or picked from the slash menu, compacts an existing, idle
conversation through the engine's `session.compact`
([2026-12-21](decisions/2026-12-21-manual-compaction.md)): Codex and Claude always, Copilot and
Antigravity while their agent offers the command in that conversation. The direct Codex transport
calls `thread/compact/start`. It is a client command, not a model prompt. Arguments/attachments
and use during an active turn are rejected. The RPC acknowledgement alone does not indicate
completion. Older engines and servers return a visible error; there is no prompt fallback.
A refusal leaves the conversation Ready. The turn's end says "Context compacted" only with the
provider's own marker, and otherwise that the command finished without confirming a compaction.
It keeps the reply the conversation waits for.

`/handover` moves an idle conversation outside a team to a new context through
`session.handover` ([2026-12-30](decisions/2026-12-30-session-handover.md)). The agent's answer
in that turn is the note the next context starts from. Settings can also ask for it when a
finished turn leaves more context than a limit; this is off by default.
Saved compaction items are also shown when conversation history is restored.

The daemon also compacts a resting conversation, or a team's leader, shortly before its
prompt cache expires ([ADR 0139](decisions/0139-idle-compaction.md)). The transcript shows
it as an "Idle compaction" notice, not a user message; it does not mark the conversation
as awaiting a reply or unread. Settings → Providers → Context while away turns it off.

## Current behavior

Desktop read acknowledgements use the latest event cursor received by the daemon
transport for that session generation, rather than the older catalog snapshot.
Opening a completed conversation and switching away keeps it read; a subsequent
background completion still makes it unread. A rename, usage row, work report or
background job state that the daemon records around that moment does not. This is
covered through a real local daemon with a fake provider, without consuming provider
quota.

New conversations receive a short title from the first request. When a pasted
handoff contains an explicit `User request:` line, that request supplies the
title instead of the handoff instructions. Provider-suggested titles use the
same length limit; manually renamed titles remain under user control.
On daemon startup, a legacy title containing both `User request:` and a pasted
response-preferences block is shortened and persisted once.

The product sidebar lists recent repositories. Clicking a repository name
collapses or expands its conversations; expanded groups show the five newest
threads and keep running or selected ones visible. Its add action opens a folder
chooser; recent linked worktrees
are grouped by their main repository path so each repository appears once.
The sidebar uses the main repository name even while a linked worktree is active.
An open folder with no listed conversation adds its repository's group. An open
conversation stays under the group it was created in; a checkout of another
repository that it runs in, such as a team member's task checkout, adds no group.
Spotlight searches only files and Atlases; it never switches repositories or
worktrees and has no `@` scope filters. Repository-name lookups run off the GUI thread and only when the workspace path
changes; replay/status updates must not launch synchronous Git work on the UI.
Pickers first read persisted SQLite metadata, then refresh names from background
Git validation. See [ADR 0004](decisions/0004-repository-navigation-metadata-cache.md)
for cache location, invalidation, and the separate action-time routing checks.

A circular usage ring sits at the bottom-right of the composer, next to Send,
and opens the context-and-limits panel. The sidebar footer still shows the weekly
account quota as an inline summary when that value is available. Context data is
shown only when the active provider reports an exact current-window value; it is
never inferred from cumulative token usage.
The panel's 5-hour, weekly, and model-scoped rows are account-level values, not
per-conversation counters. The Compact session action is available only for an
idle Codex conversation with reported context data and submits the existing
`/compact` command. A usage snapshot carries its provider id; a snapshot for a
different provider is never rendered. Conversation rows store the selected
provider, so the usage ring and plan-limit rows follow the active conversation
instead of always showing Codex weekly quota. Codex weekly quota is shown only
for Codex conversations; Claude and Cursor show unavailable plan limits until
those providers report their own account usage.

A new conversation starts on the model and provider last chosen anywhere. When
the daemon's `provider.runtime_status` says that provider cannot start a turn on
this machine (not installed, signed out), a conversation with no turn whose
provider the user has not picked moves to the first of Codex, Claude, Cursor and
GitHub Copilot that can, on that provider's default model, the daemon's own
order. The remembered choice is kept for machines that have it. With no provider
ready, it stays and its setup guide shows. A provider picked in the model
picker always stays.

The footer follows the active conversation's provider, falling back to the first
visible conversation when none is active; an empty list hides the footer. Legacy
conversations without provider metadata are Codex conversations. Unsupported
providers show unavailable quota, never another provider's values.

Codex quota uses the existing app-server connection: `account/rateLimits/read`
and `account/rateLimits/updated`. Only the `codex` bucket and a 10,080-minute
window qualify as weekly quota; the percentage is used, not remaining. Refresh
runs on initial workspace creation, reconnection, every five minutes while ready,
and at reset. Account changes clear old values. Missing data, errors and expired
windows show `--`; requests time out after 15 seconds without disrupting chat.
Hover the quota bar for the local reset time.

Claude's usage panel separates SDK session accounting from organization reporting.
`usage.session` carries only the captured authentication mode, configured query budget,
SDK-estimated session cost and cumulative per-model input/output/cache tokens (including
subagents). It replaces the previous reading; result totals are never summed. Restored
session history may already exceed the current query budget, whose counter excludes
that restored spend. Accordingly the panel shows the two amounts separately, with no
misleading spent/budget percentage. A new query clears its old accounting reading until
SDK data arrives. API-key mode hides subscription windows. Context occupancy remains
independent. These safe session snapshots are journaled and restored with the conversation.

A separate Admin API key in Settings → Providers enables desktop organization usage.
The existing usage popover requests the UTC calendar-month-to-date cost and token report
on opening or Refresh. When the conversation does not run on an API key (runtime
authentication, or before the first usage report), the conversation and organization
blocks sit behind one "Cost details" row, collapsed each time the popover opens; the report
is then requested when the row is expanded, not on opening. Context window and plan limits
stay visible. It covers all products and keys in that Admin key's organization,
not just FaifoCode or the inference key (which may belong to another organization).
Cost is after discounts and before credits, not a credit balance. Credit balance and
account spending limits remain in Anthropic Console; no inferred balance is displayed.
Organization reports are available locally and through the paired iPhone read-only
configuration extension. They are cached in host memory for five minutes, and show the
report's data freshness timestamp. Errors never appear as zero usage. See ADR 0026.

Context occupancy is the current window only, never lifetime or per-turn totals.
Codex uses `thread/tokenUsage/updated` (`last.totalTokens` against
`modelContextWindow`). Claude uses Agent SDK `query.getContextUsage()`
(`totalTokens` / `maxTokens`), with a result `contextUsage` fallback. Cursor
uses ACP `session/update` `usage_update` (`used` / `size`), and a prompt result
only when that result includes a window size. The daemon journals each snapshot
as `usage.context` so the composer panel can restore it with the conversation.
A conversation stays at Not reported until its provider has sent that
current-window value.

- The Codex CLI is discovered from `PATH`, `~/.local/bin/codex`, Homebrew, or
  `/usr/local/bin/codex`.
- A discovered CLI path (not one given with `--codex`/`--cursor` or the
  `FAIFOCODE_*` overrides) is looked up again, at most every 2 seconds, while it
  is missing or its file has gone. A CLI installed while FaifoCode runs, or moved
  by its own updater, is used on the next request or Retry without restarting
  the daemon (`ProviderExecutable`).
- The daemon's GitHub Copilot adapter uses provider id `copilot` and the
  user-installed [Copilot CLI](https://docs.github.com/en/copilot/how-tos/copilot-cli/set-up-copilot-cli/install-copilot-cli).
  It starts `copilot --acp --stdio`; FaifoCode does not bundle or download the CLI.
  Discovery checks the absolute daemon `--copilot <path>` option, then
  `FAIFOCODE_COPILOT`, then `PATH`, then the platform locations in
  [ADR 0120](decisions/0120-github-copilot-acp-provider.md#executable-discovery):
  `~/.local/bin`, Homebrew and `/usr/local/bin` on macOS/Linux, plus `/usr/bin`
  on Linux; `%APPDATA%\npm` and the WinGet links folder on Windows. An invalid
  explicit override is an actionable error, rather than a fallback to another CLI.
  Missing CLI errors link to the installation guide and explain the override.
  Sign in with `copilot login` on the machine running the daemon, or configure
  the CLI's supported headless authentication there. Authentication remains with
  the CLI; FaifoCode neither copies tokens into its journal nor calls ACP
  `authenticate`. Token absence alone does not reject a BYOK session. An explicit
  authentication failure ends the turn with login guidance; retry uses a fresh
  process. Permission, network and usage failures retain separate, sanitized
  explanations. Initialization and ordinary setup calls time out after 30 seconds;
  session creation/loading allows 120 seconds for cold MCP workers. Prompts have
  no wall-clock deadline: long-running work and human approval must not kill the
  shared process or unrelated conversations. Process exit and explicit Stop
  still end waiting turns. Streaming and cancellation use the shared ACP engine.
  The model picker receives Copilot's advertised ACP model selector from the
  daemon. FaifoCode prefers `configOptions` (including grouped choices), preserving
  its model option id and value exactly. Older `models.availableModels` catalogs
  use the compatibility `session/set_model` path only when offered by that session.
  Discovery starts a disposable initialize/session-new probe in a temporary
  directory with no host MCP servers and never sends a prompt. Concurrent requests
  share a probe; its result is cached for 60 seconds. The probe has an eight-second
  deadline and a one-MiB combined stdout/stderr budget. Catalogs are limited to 256
  models and 256-character identifiers; display labels/descriptions are bounded
  to 256/2,000 characters. The normalized catalog also has a 256-KiB JSON budget,
  reserving room in daemon frames for metadata and other providers. No reasoning
  levels or Cursor variants are invented.
  If discovery fails, only **Copilot default** is offered with a catalog-unavailable
  explanation. That choice leaves the provider's current session default unchanged.
  Explicit model selections are checked against the conversation session's own
  catalog and applied before a prompt. Switching between turns uses the advertised
  config setter (or the legacy setter); a refusal, unsupported model or unconfirmed
  config value fails the turn with an actionable error and sends no prompt.
  Model rows carry the host **Ask for permission** profile for FaifoCode approval
  requests; this does not assert a Copilot sandbox or infer a provider mode.
  Coverage uses fake ACP processes; live Copilot model behavior remains unverified.
  Copilot tool requests use FaifoCode approval cards. Allow and Refuse select the
  CLI's advertised one-time option; missing options, expiry and cancellation
  return `cancelled`. An approval never becomes an always rule. Pending requests
  belong to one turn/process; an old card cannot authorize a replacement request.
  Copilot permission modes are not yet verified, so even Full access does not
  bypass these cards or claim to enforce a filesystem sandbox.
  Browser MCP uses the same host Browser settings as Cursor: the daemon injects
  the resolved stdio server on new/resumed sessions, adds routing instructions
  separately from user text/images, and signals cleanup on completion, failure,
  cancellation and shutdown. Disabled/invalid settings inject no browser server
  and send unavailable guidance on the next turn. Tool images are preserved in
  canonical transcript content for the existing gallery.
  Copilot's authenticated MCP identity schema is unverified. Browser requests
  therefore still ask for approval, including familiar titles and Cursor-shaped
  `rawInput` identities. No project MCP file or turn-supplied server map overrides
  the host Browser settings; no blanket allow-all CLI flags are added.

- The daemon's Google Antigravity adapter uses provider id `antigravity` and the
  user-installed Antigravity CLI (`agy`). It starts `agy acp` through the shared
  ACP engine; FaifoCode does not bundle, download or modify the CLI
  ([decision](decisions/2026-12-17-google-antigravity-provider.md)). Discovery
  checks the daemon `--antigravity <path>` option, then
  `FAIFOCODE_ANTIGRAVITY_CLI`, then `PATH`, then `~/.local/bin/agy` (where the
  official installer puts it), Homebrew and `/usr/local/bin`. Missing CLI shows
  `curl -fsSL https://antigravity.google/cli/install.sh | bash`
  (`irm https://antigravity.google/cli/install.ps1 | iex` on Windows). Google's installer
  takes no version, so it installs the latest release, which may be newer than the tested one,
  and it leaves an existing `agy` as it is. `agy update` also takes no version. The daemon
  reads `agy --version` (ADR 0015): a release below the minimum is not started, one newer than
  the tested release runs with a notice, and `agy update` is offered only below the tested one. The `agy` processes
  FaifoCode starts get `AGY_CLI_DISABLE_AUTO_UPDATE=true`; the user's own runs still update
  themselves. Sign in with `agy login` on the machine running the daemon. Sign-in, entitlements and quota
  stay with the CLI: FaifoCode never reads its credential files or calls ACP
  `authenticate`. A sign-in failure ends the turn with `agy login` guidance;
  quota and rate limits become "Google Antigravity usage limit reached"
  (readiness `limit_reached`). Google API keys and OAuth tokens are removed from
  every provider explanation before it is journaled.
  The picker lists models from a separate `agy models` process (30-second
  deadline, cached for ten minutes). Effort variants (`-low`, `-medium`,
  `-high`, `-xhigh`) are grouped into one family with an effort slider. Before
  the prompt a turn sets the session's `model` and `thought_level` config
  options; a model the session does not offer fails the turn without prompting.
  If listing fails, **Antigravity default** keeps the CLI's own choice.
  Model rows offer **Ask for permission** (ACP mode `default`) and **Full access**
  (mode `auto`, with FaifoCode approving what Antigravity still asks). Its `plan`
  mode still edits, so there is no read-only profile or read-only retry. For the same reason a reviewer, or a leader that reviews, runs
  on Antigravity only with the team's Full access, as on Codex and Cursor, and
  the daemon checks the reviewed branch after each review.
  When a turn starts and when it ends the adapter reads `agy usage --json`
  (no quota; one read at a time, reused for 20 seconds). Each model group's
  5-hour and weekly limits become `usage.limits` rows ("Session · 5 hours ·
  Gemini", "Weekly · Gemini") that the usage popover shows as it does Claude's
  and Codex's. A failed read changes nothing. Browser, computer and team MCP servers are passed in
  `session/new`, as for the other ACP providers. Coverage uses a fake `agy`;
  the authenticated CLI was checked by hand through initialize and
  `session/new` only.

- The daemon's Grok Build adapter uses provider id `grok` and the user-installed
  `grok` program, started as `grok agent stdio` through the shared ACP engine
  with self-update off
  ([decision](decisions/2026-12-25-grok-build-provider.md)). FaifoCode never
  calls `agent`, and does not bundle or download the program. The install command
  is the pinned npm package (Node 20 or newer); sign-in is `grok login`, or
  `grok login --device-auth` on a remote machine, or `XAI_API_KEY`. Model rows
  offer **Ask for permission** and **Full access**; there is no read-only
  profile, so a reviewer runs on Grok only with the team's Full access. Steering
  a running turn, forking a conversation, plan and ask modes and account usage
  are not available. Coverage uses a fake server, and the pinned npm program has
  been run against a loopback model server on macOS, Linux and Windows. No real
  account has been used.

- Cursor is retired in the first release: it is not offered and its CLI is not
  looked for or run. Stored conversations and teams still open and read, and a
  message needs another agent first
  ([contract](retired-provider-contract.md)). The adapter and its tests stay in
  the tree; the next item describes it.

- The Cursor CLI is discovered from `PATH` and `FAIFOCODE_CURSOR_AGENT`. On
  macOS/Linux the fallbacks are `~/.local/bin/agent`, Homebrew, and
  `/usr/local/bin/agent`. On native Windows the installer puts `agent.cmd` in
  `%LOCALAPPDATA%\cursor-agent`, which GUI apps often miss even after a
  successful install, so the daemon probes that folder and launches `.cmd`
  through `cmd.exe /c` (`.ps1` through PowerShell) without a console window.
  Grok Build also installs itself as `agent`. A program whose real path is in
  `.grok/bin` or `.grok/downloads`, or whose `--version` line starts with `grok `,
  is never run as Cursor: the daemon passes over it to `cursor-agent`, the
  well-known places and, on macOS/Linux, the newest release left in
  `~/.local/share/cursor-agent/versions`. A discovered path is checked again each
  time it is used, so switching `agent` while the engine runs takes effect. While
  `agent` is Grok Build the sign-in command shown uses `cursor-agent`, and the
  update command is the installer (`agent update` would update Grok Build). With
  no Cursor left, the message says `agent` is Grok Build and that reinstalling
  Cursor points `agent` back to it. `FAIFOCODE_CURSOR_AGENT` naming Grok Build is
  reported, not replaced.
  FaifoCode never bundles the CLI. Missing CLI shows the platform install command
  (`curl … | bash` or `irm … | iex`). A signed-out CLI tells the user to run
  `agent login` (and the `agent.cmd` path on Windows if `agent` is not on PATH).
  The Cursor picker lists models from a separate `agent models` process. CLI
  ids that only differ by effort (`-low`, `-high`, `-xhigh`, …) are grouped into
  one family; Fast variants are omitted when a non-fast sibling exists. Selecting
  a family pins ACP with `--model` and `session/set_config_option` using the CLI
  id for the chosen effort. The effort slider appears when a family has more
  than one variant. Cursor ACP Auto is config value `default` (CLI still lists
  `auto`). Setting `auto` or `auto-smart` over `session/set_config_option` is
  invalid. Auto has no Cost/Balance/`optimize_for` parameter on ACP; those exist
  only in Cursor desktop. Composer 2.5 and Grok expose a `fast` select that
  defaults to on, so FaifoCode sets `fast=false` unless the user picked a Fast
  CLI variant, and sets `effort` when ACP advertises it. Newer ACP catalogs
  encode those flags in the model value itself (`composer-2.5[fast=false]`);
  FaifoCode prefers that advertised value over the bare id.   ACP Auto at a usage
  cap, or a Free-plan CLI refusing named models (`Upgrade your plan`, `Named
  models unavailable`), is journaled as a `runtime.error` that names the Agent
  CLI account from `~/.cursor/cli-config.json` and shows `agent login` — Cursor
  desktop and Agent CLI use separate logins. FaifoCode does not silently switch to
  Composer. A following `turn.completed` failed event without an
  error object must not add a second transcript row of `{}`. An ACP turn's text
  between tool calls is one `agentMessage` per stretch, `commentary` while the
  turn runs, and its last stretch is completed again as the `final_answer`, as the
  Claude sidecar reports it; item and turn ids are unique per turn, never reused
  by a restarted CLI. A Cursor MCP call (`rawInput.providerIdentifier`,
  `toolName`, `args`) is an `mcpToolCall` with `server`, `tool` and `arguments`;
  its first update, titled `MCP: …` with neither name, is left out. Cursor ACP
  `cursor/ask_question` requests are blocking: FaifoCode presents a structured
  Question card and returns the selected option ids, never acknowledging the
  request as skipped. Tool/file approvals use the mock's Approval card:
  "Approval needed · <tool>" (Background task, Command, File change,
  `server.tool`, Claude or Cursor tool), the reason, the directory, the whole
  command in a code block and the environment variables a background task sets or
  removes, with Allow once and Deny. Below the command the card counts its lines
  and characters and names long runs of blank lines or spaces. Characters that
  would be invisible are written as `\u{...}`. When the daemon is too old to say
  whether the command is complete, the card says that it may not be
  ([decision](decisions/2026-12-24-approval-question-copies.md)). A settled approval is one note: Approved, Denied or Approval
  expired, then the tool and command. `approval.resolved` records
  `answers.decision`, so a restored transcript and other clients show how it
  ended; older journals read "Approval closed". Question and
  Approval rows are never folded into an activity group: one that arrives
  between commands splits the group so the card stays on screen. Both cards
  show the full question text, and an answered card is read-only. Expired unanswered
  questions remain in canonical history but occupy no visible row or transcript
  geometry, including on history/cache reload. Permission-approval receipts stay visible. A
  declined approval reads as declined, not with the granted checkmark. Claude exposes
  tool permissions but no structured user-question surface through its Agent
  SDK sidecar. Claude lists models from the Agent SDK sidecar (`supportedModels`), falling back to
  the `opus` / `sonnet` / `haiku` aliases when that listing is empty.
- FaifoCode starts one lazy `codex app-server --stdio` process for the application.
- Every canonical worktree path owns an independent conversation registry. Each
  conversation retains its transcript, status, and Codex thread id.
- Each Agent Workspace view owns one active `AgentMessageModel` and one
  `TranscriptView` ListView. Session storage owns conversation history; switching
  does not retain hidden models/delegates. `TranscriptMessage` owns the message
  layout and `TranscriptActivityRow` uses the renderer-family registry. Scroll
  state is independent of content growth; viewport anchors remain keyed by scope.
- Activity expansion and gallery batch size are remembered by
  conversation/message key, bounded to 256 recently used entries. Detail/payload
  roles above 32 KiB contain references, not full JSON. The resolved-payload cache
  is limited to 64 entries/4 MiB. Evicted/oversized entries are fetched lazily from
  the owning active session and checked against the reference hash; stale scopes,
  unknown fields and changed content are rejected. Oversized payloads are not
  retained in this cache. Shell commands that are clearly file reads or code searches show a
  compact semantic label (file name, line range, or query) in the activity timeline. Build,
  test, and common Git commands also receive short action labels. Opening a command receipt
  shows its sanitized original command, working directory, exit status, duration, and a
  scrollable local-only stdout/stderr stream; output follows the live command, keeps only its
  newest 128 KiB, and remains excluded from cloud/mobile projection.
  Thumbnails decode asynchronously in batches of 12.
  This bounds retained view data, not total canonical history or transient parsing
  cost; load benchmarks remain a separate cutover gate.
- Changing worktrees swaps the visible session. Turns in other worktrees keep
  running and remain marked in the worktree list.
- Final answers and public progress commentary stream into existing transcript rows;
  private reasoning remains hidden. The one exception is the running line: while a
  turn works it reads "Working · <heading>", where the heading is the bold title at
  the start of the provider's latest reasoning summary, first letter lowercased
  (#385, as Codex CLI shows it). The summary's body and the reasoning content stay
  out of the line, the transcript and its copy; the heading clears when the turn
  ends. Each conversation keeps its own heading and the line shows the selected
  one, so another conversation in the same worktree never changes it. The heading
  appears when a reasoning item completes; streaming it from summary deltas is
  #397. Command activity updates
  its compact receipt without rendering output. The transcript viewport leaves a
  fixed 20 px gap above the composer in idle and streaming states.
  Streaming preserves reading intent: a viewport following the bottom continues
  following new content. Ending a scroll within 32 logical pixels of the bottom
  resumes following regardless of scroll direction; farther away preserves the
  historical reading position.
  The run-status footer shares the rows' visual anchor compensation.
  The Working indicator uses the kit's shared stepped animation clock. Restore
  motion and conversation shimmer remain disabled. Indicators stop while idle,
  restoring, hidden or minimized; the shared clock slows when the app is inactive.
  Set `FAIFOCODE_REDUCED_MOTION=1` before launch for the static control. CPU savings
  remain unverified until measured on the same visible transcript and hardware.
- Assistant bodies above 16 Ki characters become independently virtualized
  Markdown block rows. Pathological snapshots are segmented away from the UI
  thread and published from the retained edge in bounded batches. Daemon-backed history keeps a bounded selected window;
  evicted edges remain reloadable from the durable local journal.
- Opening a daemon-backed conversation for the first time reads and publishes its
  newest turn first. The preceding two turns load afterward; later pages stay lazy.
- Returning to a conversation whose retained window is still current shows that
  window as it was, without a daemon read. The window is current when nothing
  newer was trimmed off, no event of the conversation arrived while it was
  inactive, and the daemon client still holds a ready window for it. Re-reading
  it would replace the reader's rows with the newest turn and then prepend the
  rest: two more transcript rebuilds and a lost reading position.
- Any other return (new events while inactive, a trimmed newer edge, a reconnect
  or an expired cursor) reads the newest three turns in one request while the
  cached rows stay visible, then replaces them once. A running conversation no
  longer replays a long inactive gap before showing its latest page. Cached
  conversations remain sendable while the newest page refreshes. Live rows and
  assistant deltas newer than that page's snapshot survive its asynchronous
  installation.
- `faifocode_conversation_return_benchmark` (`FAIFOCODE_BUILD_BENCHMARKS=ON`, Release)
  measures A -> B -> A through the real manager, view and an in-process daemon on
  its own thread: transcript replacements, daemon reads, GUI busy/CPU time, the
  longest GUI stall and frame gaps. Run `clean` (nothing changed) and `dirty` (the
  window was invalidated while away). The window stays on top because macOS stops
  rendering occluded windows; rounds without frames are not valid.
  `FAIFOCODE_BENCHMARK_SCREEN=<name>` places it on another display.
- FaifoCode enables Codex's `default_mode_request_user_input` feature when starting
  the app-server, so both regular and planning turns can ask structured questions.
  `request_user_input` pauses the turn on an inline Question card. Questions are
  presented one at a time with selectable options, optional free-form/secret
  input, Back navigation, and a compact answer receipt after the final submit.
  Switching worktrees or conversations keeps the pending card with its owning
  session. Stopping the turn dismisses unanswered requests so the app-server is
  not left waiting.
- Codex async assistant questions are scoped to the turn that emitted them. Completion,
  interruption/provider stop, or a new turn expires unanswered async cards through the canonical
  `question.expired` event. They remain read-only in history and cannot reopen from a late item
  replay. A queued answer can steer only its original active turn; it cannot start a later turn.
  Blocking provider approval/input requests keep their existing arbitration semantics.
- Pending question drafts are retained only in a bounded in-memory cache keyed by
  transcript scope and request identity. Delegate recycling and conversation
  switches therefore preserve non-secret and secret input without writing either
  to settings; answered, expired, and evicted requests discard their draft.
- Streaming presentation is coalesced independently of canonical session state;
  see [chat pagination](chat-pagination.md) for latency and flush semantics.
- Repeated Git/worktree status refreshes on the same active path do not rescan
  skill files. Switching paths and explicit skill-picker refresh still reload
  discovery; ordinary Git status updates are not skill-discovery triggers.
- Consecutive tool steps within the same turn collapse into a muted summary line.
  Browser-only groups read as `Used the browser`; text-only observations join the group.
  `browser_capture` and `visual_compare` always stay outside groups, including while
  running or when evidence is unavailable. Any other tool returning images also stays
  outside, so its evidence remains visible. Command output remains collapsed,
  including failed commands.
  Opened groups hang under a rail. User requests have a You label and accent bubble;
  final answers omit the provider heading. As in Claude, an agent turn has one
  copy action, shown on hover or keyboard focus below its last answer once the turn
  is done; it copies the text the agent wrote in that turn, without commands, files
  or tool steps.
  Browser targets offer a compact Open action. Conversation export remains at the
  right of the footer, separate from answer copy.
- Deferred activity details resolve from the external payload owner first, then the
  retained canonical row with the same payload hash. This keeps large command output
  expandable without eagerly rendering it.
- Transcript copy buttons (request, response and code block)
  share `TranscriptCopyButton.qml`. A click swaps the copy icon for Lucide's
  check and the label for "Copied" for 1.5 s, then the button returns to idle.
- Transcript text is selectable per message. A press into the transcript gives the
  embedded Quick window keyboard focus, so Cmd+C copies the selection and Cmd+A
  selects the focused message even while an agent detail editor is open. While
  any agent workspace (including the Atlas chat) holds focus, the Edit menu's
  commands stay enabled and act on the focused transcript text or composer: AppKit
  claims the key equivalent of a disabled menu item without delivering the key,
  so a disabled Copy swallowed Cmd+C. Read-only transcript text claims Copy and
  Select All in `ShortcutOverride`, which Qt consults before firing the menu item;
  a command chosen from the menu is sent directly to the focused Quick item as
  its shortcut. It must not pass through the Quick window's shortcut map: that
  reactivates the same menu action and can overflow the main-thread stack.
  Selection cannot span messages, because each message is its own text item.
- Daemon approval resolution/expiry closes a restored pending question and blocks
  resubmission. When the journal supplies only the approval ID, the receipt says
  closed rather than inventing an answer. Copy/export uses sanitized presentation
  data and redacts secret answers; replay never opens resource links automatically.
- Typing `$` in the composer offers matching project and user skills. Selecting
  `$skill-name` attaches that skill's `SKILL.md` instructions to the submitted
  turn, including steering input, without enabling it persistently. The
  transcript shows only what the user typed: `session.start_turn` and
  `session.steer` carry it as `display_text`, which the daemon journals while
  the provider receives the wrapped prompt. `/skills`
  remains the workspace-level manager for skills that should accompany every
  turn. A project skill shadows a user skill with the same invocation name, and
  both shadow a built-in skill. FaifoCode ships `ket-atlas`, `enterprise-grade`,
  `frontend-design` and `faifo-design`. The host policy routes applicable tasks
  to the relevant files without a mention. UI tasks follow the user's choice or
  the project's existing design system or style (ADR 0021).
  Switching worktrees rescans the skill folders on the thread pool. Until that
  scan lands the previous list stays, and a prompt or steering input sent in that
  window rescans synchronously first, so it never carries another worktree's skills.
- Every daemon conversation shows its number (`#4821`, ADR 0027) at the start of
  its sidebar row; the header shows the title. The row under the composer
  (`AgentComposer.qml`) reads attachments, the schedule clock, permission, branch
  and, at the right, the model and context ring. The clock is an icon whose
  colour shows an active schedule and whose tooltip and accessible name say what
  it does or when it runs next. The branch button (`ComposerBranchButton.qml`) is
  as wide as the branch name, at most 200 points, and opens the repository and
  worktree picker; a team leader with an integration branch sees it without an
  arrow, cannot press it and finds why in its tooltip. A narrow composer keeps
  icons only, the model's name is what shortens, and in the narrowest column
  beside the Editor the arrows go too. Typing `#` or `@agent/` in the composer offers
  numbered conversations by number or title; the daemon lists the ones a
  message names for the agent, which contacts them through `faifocode_agents`
  only when asked. The content pane beside the transcript opens at 45% of the
  workspace (transcript 55%) and keeps any width it is dragged to while its tabs
  change. A turn another agent started shows its message as a
  user bubble under a muted "From @agent/1093 · title · provider" label
  (reviews keep "Review request from …"). A team's own message (#468: an assignment, the
  leader's digest, a review request or its verdict, an answered decision) is drawn as one
  card instead: kind and team, the task and its title, the facts, criteria, changed files,
  findings, digest groups with what needs the leader marked, or the question and answer.
  `agent/TeamTranscriptBlocks` reads the card from the message's text, so
  `faifocode_team_transcript_contract_tests` runs the daemon's real texts through it; a message
  it cannot read, or a kind it does not know, stays the bubble with its text. Open T-n opens
  the task on the team page. A prompt's images lead its bubble and a steer adds "Sent
  while <provider> was working" below it, naming the provider its `turn.steered`
  event records (older steers read "the agent"). The sender's transcript adds the mock's note for
  each message it sent: "Message to @agent/1093" (or "Reply to", "Notice to"),
  then "title · provider · Sent · reply requested" and the first 500 characters
  of the text, which the daemon journals on the `sent` event. Later states of
  that message (held, expired, not delivered) and its reply ("Replied") update
  the same note, live and within a restored page; a reply in another page
  leaves the note at its last state. Incoming held messages and reviews keep
  their notices. While a
  turn another conversation started is running, its sidebar row ends with a
  muted "from #4821" and the tooltip names that conversation.
- Typing `@` offers files and folders of the conversation's worktree (tracked and
  untracked, not ignored). Choosing one inserts `@path` (`@"path"` when it has
  spaces; folders stay open so their children can be picked). On submit and
  steering, mentions that resolve inside the worktree are listed for the agent
  as referenced paths. A mention that is absolute, home-relative, `..`-relative
  or a symlink leading out of the worktree blocks the submission and keeps the
  draft; text such as `@handle` that names no path stays plain text.
- Text files opened from chat links use closeable Agent detail tabs beside the
  conversation. Links come from model output, so only viewer types (images
  including SVG, PDFs, audio, video) open through the operating system's default
  application, inside or outside the execution worktree. The app opens any local
  file the user can read; what an agent may read is the provider's permission.
  Directories, application bundles, executables and every other type are revealed
  in Finder/Explorer instead (`MainWindowTranscriptLinks.cpp`). `http`, `https` and
  `mailto` links open; other schemes ask first, showing the URL, and UNC or
  `file://host` links are refused before any file access. Inline-code file
  references resolve suffixes against the background `@` mention listing
  (`git ls-files -z`), so formatting never runs Git on the GUI thread; when that
  list arrives, shown messages are formatted again (`fileLinksChanged`). Code spans
  starting with `//` or `\\` are never looked up, so rendering cannot reach a UNC
  share.
  Transcript activation checks MIME type and a bounded content sample before
  entering the editor route; text links retain source-line navigation. Explicit
  editor and Git diff actions are unchanged. The detail-tab context menu can close
  one tab, the other tabs, or all tabs. A text-file link outside the current workspace is routed to its owning
  repository and exact linked worktree; an existing repository window is reused,
  or a new window is opened when needed. Agent detail tabs never reveal the main
  editor split as a third column. With focus in a detail editor, Find/Replace (⌘F, ⌘⌥F)
  opens the shared find bar under the detail tabs and Go to Line (⌘L) moves
  that editor; with focus in the transcript, Find searches the conversation. Inline Markdown links remain directly clickable
  while response text stays selectable. Bare HTTP(S) URLs in assistant prose are
  converted to explicit autolinks before Markdown import, including loopback URLs,
  ports, query strings and fragments. This uses the existing link hover/open route;
  code spans/blocks and explicit Markdown links keep their original meaning, and
  copy/export keeps the original source. The row measurer uses the same preparation.
  Responses retain distinct paragraph, list, and heading
  spacing for long-form answers. Headings stay close to the body size (1.25x for
  H1, 1.125x for H2, body size below) at semibold, bold text is semibold, and
  inline code uses the editor font at 0.875x the body size minus 1 px (code
  blocks at the body size minus 2 px, 10 px minimum for both), instead of Qt's
  Markdown defaults of 2x headings and bold weight. Raw HTML in an answer is
  shown as text: `chat_markdown::escapeRawHtml` escapes any `<` that could open a
  tag outside code before Qt imports the Markdown, because an unclosed tag such
  as a `<title>` placeholder hid the rest of the answer except its code spans.
  The row measurer applies the same escaping. The bare-URL autolinker stops at a
  backslash, so a URL just before an escaped tag still closes its autolink. Code keeps
  the body colour. Inline code is plain monospace text, as in the kit and the mock,
  with no chip or extra tracking. Code blocks keep their frames.
  Nothing a model writes reaches the network. `installLocalOnlyNetwork` gives the
  transcript's QML engine a network manager that serves only `file:`, `qrc:` and
  `data:` URLs and fails every other request before any lookup. An inline
  `![alt](https://…)` is shown as a link to the image (`chat_markdown::prepareForDisplay`).
  A file path that names another machine (`file://host/share/a.png`, `//host/share/a.png`,
  `\\host\share\a.png`) counts as remote: opening it would connect to that host, on Windows
  over SMB with the account's credentials. `transcriptMayOpen` allows such a path only inside
  the conversation's worktree, when that worktree is on the share itself.
  A reference-style remote image stays a broken image that is never fetched. An inline
  local photo is drawn as an 88 px thumbnail, and the document keeps it at that size
  for the screen's density instead of the full decode. Links take the kit's link
  colour on every format pass, so they follow a theme change. Qt's Markdown importer
  had kept the colour from the theme in use when the answer was parsed.
  The layout trace (`FAIFOCODE_CHAT_LAYOUT_TRACE`) is off unless that variable names a
  file. It records geometry and keys, never message text.
  Their fill and border come directly from `FaifoTheme.codeBlockRecipe`, using the
  kit's panel-subtle surface in each theme. Appearance-driven rich-text formatting
  waits until QML font and width bindings settle before measuring overlay frames.
  `TranscriptTableStyle` removes Qt 6.11's extra empty paragraph in a populated
  table cell after a code fence, preserving intentionally empty cells and header
  emphasis. Table padding owns cell spacing; code frames retain separation from
  the following table. The transcript and
  composer share one reading column, 760 px by default: as in the mock, answer
  text, code frames and the composer span the whole column, and rows keep a
  20 px inset from the pane's edges only when the pane is narrower. Settings > Typography >
  Conversation width offers Wide (864 px, close to Claude's wide reading column),
  Extra wide (1200 px) and Full width; a Wide saved as 960 px before it was narrowed
  still reads as Wide. Like the other Typography fields, the choice applies as it is
  made (ADR 0103), and Restore defaults covers it. It is stored in the desktop app's
  `agent/conversationWidth` setting and applies to the AI workspace only; Atlas's
  embedded chat keeps the default column.
- Changed-file cards show paths from the worktree directory instead of the full
  machine path. Left-click opens the diff in the owning repository/worktree, while
  the context menu can copy the absolute path, reveal it in the platform file
  manager, or open the complete file in the owning FaifoCode repository window.
- Stop sends `turn/interrupt` to the selected conversation. On Windows a stopped Claude turn
  also ends the commands it started ([daemon architecture](daemon-architecture.md)). The daemon
  stores a stopped turn as interrupted, so it is not listed as an unread result. New conversation
  keeps existing conversations available, including ones still running.
- Conversation ids, thread ids, titles, and the active selection are stored in
  `QSettings` and resumed after restart.
- The product sidebar is organized repository > conversation > worktree. Clicking
  a repository name collapses or expands its conversations; a repository with no
  conversations still opens that folder. Conversations across all of a
  repository's worktrees are ordered by when their latest turn started, so
  sending a message, from the desktop or a phone, moves that conversation to
  the top; ties and conversations that never started a turn follow by title.
  Repositories follow by name (case-insensitive), then path; conversation and team
  updates never promote a repository. Opening or switching one also keeps that
  order. Repositories the user pinned (**Pin to top** in the repository header's
  context menu; **Unpin** to undo)
  come first, in the order they were pinned, with a small pin after the name.
  The native sidebar field filters repository names/paths and conversation titles, ignoring case;
  it does not search transcript text. A matching repository shows all its conversations; a
  matching conversation keeps its repository and team ancestors. While filtering, matching
  branches temporarily expand and preview limits yield to results. Clearing the field restores
  saved folds and the normal preview; a nonmatching query shows an explicit empty result.
  Filtering never selects a conversation, changes pins or reorders repositories, and its temporary
  query survives local and selected-machine updates without being saved to preferences.
  Cmd+Option+K (Ctrl+Alt+K elsewhere) focuses the field; Escape clears it and Enter stays in place.
  Cmd+P remains global Spotlight; Cmd+K remains available as the editor's chord prefix.
  `faifocode_sidebar_filter_tests` exercises this with synthetic models and isolated settings,
  including local/selected-machine refresh, keyboard routing and live theme/zoom. Run it
  with `QT_QPA_PLATFORM=cocoa` for native macOS verification; setting
  `FAIFOCODE_SIDEBAR_FILTER_CAPTURE` to a private output directory saves synthetic sidebar captures.
  Pins are this Mac's: kept in `QSettings` (`sidebar/pinnedRepositories`) by
  canonical path, a pin whose folder is gone is dropped silently, another
  machine's repositories cannot be pinned, and phones do not receive them.
  A conversation's group is fixed: it stays under the repository it was created
  in (the daemon's write-once navigation repository, separate from execution), and a team member stays
  under its team, whatever worktree or repository the conversation later runs
  in. Switching worktree or repository, from the worktree picker or a team task
  assignment, changes only the execution context (Source Control, Files and the
  composer's repository and branch), never the row's group or the repository
  order; the highlighted repository is the open conversation's group. Desktop
  resolves that recorded repository, and a team's, to its canonical path before
  grouping, so a repository that moved and left a link at its old path keeps one
  group. On Windows that includes an NTFS junction between local drives, in
  Desktop and in FaifoEngine: stored paths are followed when they are read and
  never rewritten, and file operations keep the path as written. The sidebar
  loads conversations at window start in every mode: the agent
  pane is created hidden for it and is shown only when opened. The daemon treats a
  turn's `worktree_path` that resolves to the session's recorded worktree as the
  same checkout and keeps the recorded path, under which provider history was
  written. The start time
  (`lastTurnStartedAt`) is the daemon's: the journal stamps it on the session
  with each `user.message`, `session.list` reports it, and the heartbeat seals
  it into the session metadata for phones, which apply the same order. Each expanded
  repository shows the five
  newest conversations and keeps any running or selected conversation visible,
  with Show more revealing the rest. A completed background conversation is
  marked with a blue check until it is opened; Desktop persists that read marker
  in the daemon journal (`last_seen_cursor` via `session.mark_seen`) so rebuilds
  and relaunches keep the same unread state. Opening the conversation, or
  completing a turn while it is selected, advances the marker. A later background
  completion makes it unread again. The sidebar rotates the working indicator,
  drawn in the main text colour, while an agent turn remains active.
  Collapse state is stored in `QSettings`.
  Opening a conversation switches the window to the worktree it runs in. A
  conversation owned by another repository routes to that repository's window.
  Activating that worktree publishes the chosen conversation directly, so the
  transcript resets once instead of first showing the worktree's previous
  conversation.
  Right-clicking
  a conversation of the open worktree exposes Fork this conversation, Archive and
  Delete actions. Right-clicking the transcript offers Copy (the selected text),
  Copy conversation (Copy loaded conversation while a turn runs, Cancel copying
  conversation while history is fetched, like the footer button) and Fork this
  conversation for the active conversation; rows with their own menu (changed
  files) keep theirs. Forking is enabled only for a started, daemon-backed
  conversation whose provider reports `threadFork` (only Codex and Claude). The
  fork is titled "<title> (fork)", keeps the worktree without owning it, and
  opens selected (ADR 0016). Running conversations may be forked;
  the source keeps running while the copied transcript is settled in the ready fork.
  A fork contains the provider history available when its native fork call executes,
  not future output from the source.
  Deletion confirms the local transcript, optional removal of every worktree
  stored for that conversation, and optional force-delete for those worktrees.
  The card says what else goes (T-60): Codex and Claude threads only this
  conversation used are deleted with it; other providers, such as Cursor, keep
  their own history, which lives outside FaifoCode-owned paths, and the conversation
  is deleted locally instead of being refused (see `docs/daemon-architecture.md`).
  Deletion failures open a visible error dialog even when the status bar is
  hidden. Confirmation keeps the original worktree/conversation identity;
  asynchronous failure retains the conversation rather than hiding its history.
- Daemon discovery restores that persisted conversation registry before merging
  durable sessions, so a reconnect cannot replace UI conversation ids or custom
  titles with default placeholders. Non-custom titles follow the daemon journal.
  Renaming an attached conversation updates both the daemon journal and Codex's
  user-facing thread name; provider title changes flow back through normalized
  daemon events.
- Daemon transcript restore prioritizes the selected conversation, then the
  other conversations in its worktree, before continuing through cold sessions
  in the background. A loading overlay covers only the selected chat pane; the
  worktree and conversation sidebar remains interactive. The render-first state
  names the operation, keeps an accessible Settings action available, and does
  not expose machine paths. Selecting a cold
  conversation reprioritizes it and shows the same pane-local overlay until its
  replay finishes. The overlay uses the FaifoCode mark instead of a generic spinner.
  Set `FAIFOCODE_REDUCED_MOTION=1` before launch to keep status semantics while
  disabling the repeated mark and working-indicator animation.
- The daemon maintains a durable compact replay projection alongside the raw
  journal. Completed assistant items replace their streaming deltas in that
  projection, so startup does not repeatedly scan and parse the full event log.
  Replay remains serialized across sessions and each response is bounded by both
  event count and encoded byte budget to protect the local IPC queue.
- Atlas Builder creates a normal worktree conversation with an `Atlas:` title,
  so its transcript is available from Agent Workspace. Its compact presentation
  hides worktree and conversation navigation while retaining transcript,
  composer, model, permission, skills, attachments, stop, and question cards.
  Selecting a builder tab restores that builder's conversation as the active
  conversation for the worktree.
- The worktree add button asks for a new branch name and a searchable base
  branch selected from asynchronously loaded local/remote-tracking refs. New
  conversation opens a wider dialog with a Base worktree selector and an
  optional Create new worktree field (placeholder: branch name). Leaving the
  field empty starts the conversation on the selected worktree. Entering a
  name creates a linked worktree from that checkout's HEAD. Duplicate branch
  names or existing worktree paths stay in the dialog with an error asking for
  a different name. Creating a worktree this way switches to it and keeps that
  conversation linked to the worktree.
  Opening New conversation also runs `git worktree list` again and updates the
  Base worktree list in place, so a worktree made outside FaifoCode (another agent
  or a terminal) appears without reopening the folder. The worktree already
  picked stays selected.
  There is no Worktrees page (ADR 0111): a worktree is created for a
  conversation and switched from inside it. Conversation deletion confirms
  whether to remove linked worktrees and whether to force that removal; Git
  still refuses the primary worktree, and a failed non-forced remove leaves an
  error after the conversation is gone. FaifoCode stores the worktrees each
  conversation owns (the primary checkout created with the conversation, plus
  any Git worktrees captured when that conversation's turn completed) for that
  cleanup; the composer no longer shows a worktree bar. See [ADR 0010](decisions/0010-conversation-owned-worktrees.md).
- The product sidebar has no worktree level. Activating a worktree creates an
  untitled placeholder conversation; placeholders stay hidden so temporary
  review and detached worktrees add no sidebar rows. A conversation the user
  creates, including one that owns a linked worktree, is listed even before
  the first turn.

## Safety and process policy

### Externally removed worktrees

Removing a worktree directory outside FaifoCode does not delete or archive its
conversations. Existing and persisted conversations, including daemon-discovered
sessions, remain addressable without an existing directory. Stop still interrupts
the selected running session. When the execution checkout is missing, sending a
new turn requires explicitly choosing a registered worktree of the same repository.
The daemon lists replacements through its recorded repository mapping; it never
silently falls back to the main checkout. History and drafts stay in the conversation.
Desktop exposes this recovery through Choose worktree; ordinary Files/Source Control
selection remains independent. The phone keeps the draft editable but disables Send
until the replacement is confirmed. A running Codex turn may select the next turn's
checkout without interrupting the current turn or changing its event provenance.
Startup, shutdown, and pending approval states still block context changes.

The Agent Workspace marks missing paths when its worktree model refreshes,
including when the application becomes active or Git refresh fails. Selecting a
missing entry opens its conversation without switching the editor workspace to
an invalid directory. File diffs and new terminals are unavailable for that entry.
This is not a filesystem-wide watcher or an archive browser: worktrees already
pruned from Git before startup do not yet have a dedicated history discovery UI.
Directory removal does not automatically stop agents or terminal processes.

Codex threads use the selected worktree as `cwd`. The composer defaults to
`workspace-write`; users can select read-only or full access. The Codex adapter
maps these profiles to thread sandbox strings and per-turn `sandboxPolicy` objects.
The daemon uses `approvalPolicy=on-request` unless the user explicitly chooses
full execution access. Requested permissions are shown as persistent confirmation
cards, including requests that arrive while another conversation is selected.

The daemon owns provider processes independently of Desktop. Crashes and transport
errors fail affected sessions visibly; the next prompt can start a fresh provider
process and resume the saved thread. The old direct transport remains only as a
compatibility/test path.

## Intentional first-version limits

- Codex is the only provider.
- Approval prompts are not interactive yet.
- Transcript persistence is provided by Codex thread resume; FaifoCode does not
  maintain a second on-disk transcript database.
- Agent-created worktrees are attributed when a turn completes, by comparing
  `git worktree list` to the snapshot taken at `turn/started`, then stored in
  desktop SQLite. They are not reconstructed from the daemon journal or from
  scrolling the transcript.

## Browser tools

Browser tools are on by default for Codex, Claude and Cursor. The shared launch
resolver chooses the bundled runtime or `apps/browser/src/mcp.mjs` from a source
checkout with Node >= 22 and production dependencies (`playwright-core`). It
prefers system Chrome, then Edge, then cached/downloaded Chrome for Testing.
Settings probes never launch or download a browser. If automatic download is
allowed, first use may still require network access.

Settings → Browser controls "Let agents use a browser" and "Public websites
and this computer" (default, `*`; never the local network, link-local or cloud
metadata addresses) / "Only these origins" (named origins may reach the local
network). Every session uses an isolated temporary
profile. Missing runtime or invalid settings omit the injected MCP server.
Browser calls from the injected server need no per-call approval; other tools
retain the selected permission mode.

Settings → Providers lists each provider on one line: its name, support status
and installed or bundled version, with a button that copies the update command
(ADR 0015). The executable's path sits under it. The supported range and the
daemon's explanation appear only for an outdated or unreadable version; for a
newer-than-tested one the explanation is the badge's tooltip, and that provider
does not count as needing attention. A provider that is not installed does not
either: its setup guide opens from How to install. A turn on
an outdated Codex or Cursor CLI fails with that command. A newer-than-tested or
unreadable version shows a muted "Provider version" notice once per session.
`/compact` and the usage popover's compact button appear only when the daemon
reports the selected provider's `threadCompact` capability, which Codex and Claude
have. `/compact` also appears for a Copilot or Antigravity conversation whose agent
offers the command now.

Unknown Codex input never disappears silently (ADR 0015 §5). A server request
FaifoCode does not handle shows a muted "Request declined" notice. A known message
missing a required field shows a muted "Protocol error" notice naming the
method and the fields. An item of an unknown type renders as a generic activity
row titled with its type name.

Codex restarts when idle after a setting changes. Claude gets fresh MCP settings
on each SDK query; Cursor receives them when creating or loading the session
before its next turn. Running turns retain their current policy. The packaged
skill appears in the picker even outside a FaifoCode source checkout, and MCP
initialization always supplies compact browser instructions. Agents also receive
host routing guidance automatically, without enabling or mentioning the skill:
Codex gets developer instructions on thread creation/resume (direct and daemon
transports); Claude appends the policy to the Claude Code system prompt on each
query; Cursor receives a separate ACP context text block on each turn. The policy
uses that provider's captured MCP availability, preserves user text/attachments,
and directs real-browser work to `faifocode_browser`. Missing/disabled tools and
unsupported operations must be reported instead of falling back to native browser
tools, other browser MCPs, ad-hoc automation or computer use on another browser.
Computer use (desktop screen and input control) is allowed in two cases: driving
Safari when a task specifically needs Safari or WebKit, which the Chromium-only
`faifocode_browser` cannot provide, and native desktop applications that are not web
browsers. Origin denials still require a host settings change and must not be
bypassed through Safari. This is model guidance, not a new tool-execution firewall;
provider permission modes and the browser origin proxy are unchanged. See
[ADR 0013](decisions/0013-browser-agent-routing.md) and
[ADR 0014](decisions/0014-computer-use-for-safari-and-native-apps.md).

Expanded command activity shows its input once: a one-line clipped preview with
Show more on the same row. Show more reveals the full selectable input; output
and exit metadata remain separate. Closing the activity resets the input preview.

The desktop transcript shows FaifoCode browser `open`, `capture`, and `compare` rows.
Browser observation, inspection, network, logs, session cleanup, and other internal
steps remain in the canonical transcript for copy/export but do not add visible rows.
Capture and comparison images remain visible, including replayed history.
FaifoCode browser rows show an operation label and any concise failure message, without
an expandable JSON command receipt. Sanitized payloads remain available to local export.
Missing/pruned screenshots retain a visible placeholder; clicking an image opens the
existing preview.
Claude/Cursor can consume screenshot tool results, while their transcript
presentation remains the existing provider-specific behavior. See
[ADR 0011](decisions/0011-browser-tools-for-all-providers.md).

## Computer use

Settings → Computer use is off by default. It is stored as
`computer-tools.json` (`enabled`, `deniedApps`, `display`) beside `browser-tools.json`;
`FAIFOCODE_COMPUTER_TOOLS_CONFIG` overrides the path. When the setting is on and
`FaifoComputer.app` is present, each Claude query and each Cursor ACP
session/new or session/load receives a `faifocode_computer` stdio server. The
server's environment carries `FAIFOCODE_COMPUTER_CONVERSATION` and
`FAIFOCODE_COMPUTER_TOKEN`, the HMAC of the conversation ID under
`<FaifoCode data>/computer/host.key` (or `FAIFOCODE_COMPUTER_DIR`). Turn input
cannot add or replace the server. The Claude sidecar and Cursor permission
handling allow `faifocode_computer` tools only when FaifoCode injected the server.
The agent app is the enforcement point:

- A conversation sees and controls only the apps the user approved for it in
  the agent's native approval panel (`request_access`). Screenshots include
  only those apps. FaifoCode windows, the agent's own panels and the menu bar are
  never captured.
- Tiers: FaifoCode, Keychain Access, password managers and `deniedApps` are
  blocked. Browsers other than Safari are view-only. Terminals and IDEs accept
  clicks only, and `act` `set_value` counts as typing.
- Input runs in the background by default (ADR 0031). `observe` reads a granted
  app's accessibility tree, even behind other windows, and `act` drives its
  elements by reference; references go stale after any input. `left_click`,
  `right_click` and `scroll` at screenshot coordinates become accessibility
  actions on the frontmost granted app's window at that point. `type` and `key`
  go to one process: the `app` parameter, the app last acted on, or the
  frontmost app. Shortcuts first run the matching enabled menu item. Typing is
  refused when the target's focused element is a secure text field. Without an
  accessible element, calls fail with `NEEDS_FOREGROUND`.
- `"foreground": true` uses the real pointer and HID keyboard, as in the first
  release: pointer input is checked against the topmost window at the point and
  keyboard input against the frontmost app, refused while secure input is
  active. Drags, pointer moves and double, triple, middle or modified clicks
  always need it.
- The agent works on one display (ADR 0032). `display` is `secondary` (the
  default: the first display that is not the main one, or the main display when
  it is alone) or `main`. After a grant, and when `open_application` opens or
  reveals an app, granted apps' windows move to the work display, and the
  results report `movedToWorkDisplay`. `screenshot` captures the work display
  unless its `display` parameter is `main` or an ID from `list_apps`, which
  lists the displays, and answers `NOTHING_ON_DISPLAY` when no granted app has
  a window there. Granted windows that other apps hide are raised first on a
  separate work display, or reported as `covered` (their pixels may be old)
  on the main display. The banner shows on the work display.
- One conversation holds the control lease at a time. The lease ends after 90 s
  without an action. A banner with a Stop button shows while it is held, and an
  overlay pointer marks background actions. Stop, or Esc while a granted app is
  frontmost or within 15 s of foreground input, ends the lease, revokes that
  conversation's grants and answers its next calls with `CANCELLED` until the
  user approves apps again. Esc posted by the agent itself never counts.
- `startTurn` writes a remote-turn marker for turns from remote clients and
  removes it for local turns. The agent refuses a marked conversation with
  `REMOTE_TURN`.
- Each action appends a line, with its mode but without images or typed text,
  to `computer/audit/<conversation stem>.jsonl`.

Outside FaifoCode, `faifocomputer-mcp --local-client <name>` mints a token for
the conversation `local:<name>` from the user-only host key; approval, tiers,
the lease and the audit apply unchanged (see `apps/computer/README.md`).

Codex app-server binds MCP servers per process rather than per conversation, so
Codex does not receive `faifocode_computer` yet. Tools follow
`computer_toolset_20260801` names, plus `list_apps`, `request_access`,
`open_application`, `observe` and `act`. `open_application` leaves the app
behind the user's work unless `foreground` is set. `wait` is capped at 60 s.

## Live smoke test

Authenticated model calls are opt-in. The regular test suite uses a deterministic
fake app-server and never consumes quota. To run the live Codex transport test:

```sh
FAIFOCODE_RUN_LIVE_AGENT_TEST=1 build/dev/faifocode_agent_tests liveCodexSmoke
```

The live test explicitly selects `gpt-5.6-luna` with medium reasoning effort.

## Composer and provider capabilities

Desktop shows a sent message at once, as a local row carrying the send's client
message ID. The daemon journals the prompt and echoes that ID; the echo claims the
row, and a window reloaded before the echo keeps it at the end. If a stopped provider
is still settling and refuses a send before journaling it, the local row is removed
and the conversation shows **Unsent message** above the composer. **Retry message** sends the same command ID, content, attachments
and execution context. The owner can also discard the unsent message. A newer
draft and its attachments are independent of the retry. Desktop remembers the
unsent message for the lifetime of its session manager and never resends it
automatically.

Desktop recognizes daemon adapter `copilot` as **GitHub Copilot** in the model
picker, composer, Teams and restored transcripts. Its tab follows the same
setup-guide behavior as Cursor: when the daemon reports a missing CLI, the tab
opens installation/sign-in steps while Apply stays disabled. An older daemon
that supplies neither a Copilot catalog nor a setup guide leaves the tab disabled.
An existing Copilot conversation keeps its provider and draft in that case;
Send is disabled with guidance to choose another provider, even when a Codex
model shares the saved model id.
Copilot models are offered only with permission profiles supplied by the daemon;
Desktop does not inherit Codex or Cursor modes for them. A blocking setup state
also prevents applying a stale Copilot catalog.

The setup guide uses Homebrew on macOS, npm on Linux (Node.js 22 or later), and
WinGet on Windows. Commands run on the machine hosting the daemon. Sign in with
`copilot login`, or configure the daemon's supported token environment as described
in [ADR 0120](decisions/0120-github-copilot-acp-provider.md) and
[GitHub's installation guide](https://docs.github.com/en/copilot/how-tos/copilot-cli/set-up-copilot-cli/install-copilot-cli).
`--copilot` and `FAIFOCODE_COPILOT` select a custom executable location. These UI
paths do not install a CLI or run a provider prompt by themselves.

History, notifications and local/ControlV2/hosted service transport retain `copilot` as the
adapter id. Journal `cursor` fields remain event sequence numbers. No remote
wire format or transcript cursor semantics change. Availability of actual turns,
models and modes depends on the installed daemon's Copilot adapter.

- The two-row composer includes attachment chips, permission selection, model and
  reasoning selection, and Send/Stop. Enter sends; Shift+Enter inserts a new line.
- `model/list` is requested as soon as the daemon or Codex transport is ready,
  so Codex, Claude, and Cursor catalogs are already merged before the picker
  opens. Opening the picker does not start a new catalog load when models are
  present. The list is read again when a provider's blocking setup guide changes or
  goes, and when a team dialog opens; the last list stays until the new one is
  complete, also when reading it fails. A machine with no Claude to run lists no
  Claude models. Pagination is handled by the manager. Codex uses the app-server catalog.
  Claude uses the sidecar's live SDK list (with alias fallback). Cursor uses
  `agent models`, groups effort-suffixed ids into families, and advertises those
  efforts for the picker slider.
- Model entries carry a provider id, permission profiles, and default permission.
  QML renders these profiles; each adapter owns the protocol mapping. Claude
  supplies its own profiles (`read-only` / `workspace-write` / `danger-full-access`)
  and translates them to Claude Agent SDK permission modes rather than Codex
  sandbox parameters. Claude Code still sends some commands to the permission
  callback in `bypassPermissions` (its own safety checks); the sidecar allows
  them, so full access never prompts. `AskUserQuestion` still reaches the user.
  Direct (non-daemon) mode still rejects non-Codex
  submissions. Daemon mode accepts Codex, Claude, and Cursor.
- Settings are captured before asynchronous thread startup. Every turn sends the
  selected model, effort and permission, including changes on an existing thread.
- Attach images up to 20 MiB and UTF-8 text files up to 512 KiB via the picker or
  drag/drop. Images use `localImage`; text file contents become reference context.
  The backend revalidates files on submission. Unsupported files are not silently
  sent as empty attachments. Attachment-only messages are supported.
- A text file goes into the message as a quoted block (`remote::quotedAttachment`, which
  the daemon also uses for files from other devices): its name on one line, a line that
  says the contents are reference data, then the unchanged contents between two tags. The
  tags carry a random code made for each file and absent from its name and contents, so a
  file that contains a closing tag cannot end its block early and pass the rest off as the
  user's words. Line breaks, control characters and invisible format characters in the name
  become spaces. The 256 KiB message limit counts the whole block. The quoting shows the
  model where the file starts and ends; it does not guarantee that a model never follows
  instructions it reads in a file.
- Images on a Linux machine: the daemon there cannot read this computer's files, so
  Send first puts the images in its staging store (`MachineImageStage`; ADR 0007) and
  then submits the message with their ids. A new conversation gets its identity from
  `session.prepare` (ADR 0122), so its first message can carry images. The upload starts
  at Send rather than when the image is attached, since only then are the conversation
  and its provider settled. PNG and JPEG go as they are and other formats as PNG; text
  files stay inline. Meanwhile the composer keeps the draft, shows progress on each
  image, and offers Cancel; removing any attachment of the message, text files included,
  cancels too, until the message itself is on its way. Guidance goes only to the turn it
  was written for: `session.steer` names it in `expected_turn_id`, and the daemon refuses
  with `turn_changed` when another turn runs by then. That holds for guidance without images
  too: the draft stays in the composer and the window says why. An older daemon ignores the
  field, so there only the app's own check before sending applies. While the machine is being asked
  what its providers take, the first time or again, the message waits for that answer after
  the upload, and for the conversation's history if that is still loading: 30 seconds at
  most. Without an answer, or when the connection is lost meanwhile, it ends with the reason
  and the draft stays; an answer that comes later sends nothing. A history
  read that fails or gives up first (15 seconds for a transcript window) no longer holds the
  message, just as it does not hold one without images. The draft leaves the composer
  only when the daemon has accepted the turn or the guidance. A failed image, a lost
  connection, or a turn that ended before the images arrived sends nothing and says why
  under the images. A connection lost after the message left cannot be told apart from a
  refusal, so the composer asks the user to look before sending again, and the journal's
  echo clears the draft if the message did arrive. Limits: 5 images, 20 MiB each and
  40 MiB together; 4 MiB each for Cursor, Copilot and Antigravity, whose adapters drop
  larger ones, and 16 MiB each for guidance to a provider other than Claude. A daemon
  without the staging commands or `session.prepare/1`, and a provider without the
  `images` capability, are named instead of the message being sent without its images.
- Draft text, attachments and selections are retained separately per conversation
  during the current app session. New conversations copy the current conversation's
  model, effort, permission, and provider; if that conversation has no model yet,
  they use the last model the user applied. Opening an existing conversation restores
  that conversation's stored model and never substitutes the catalog default
  (Cursor Auto). The composer label always includes the provider, so Auto reads as
  `Cursor · Auto` (Cursor chooses the model for the turn).
- Presentation keeps connection availability, folder availability, history load,
  and turn activity as separate axes. The native header displays repository and
  branch labels rather than the absolute worktree path. The sidebar displays conversation
  status; scope changes cannot turn a late response into the selected conversation's
  status. The header and the sidebar
  draw no user tags and offer no way to add, manage or filter by one (ADR 0117); a team
  member's role shows as a locked label that opens the team (ADR 0114).
- Model selection uses one popover with a provider select box (label above, the
  dialog's full width), searchable models, a discrete effort slider, and
  reset-to-default. Each provider is listed company first ("OpenAI – Codex",
  "Anthropic – Claude", "Anysphere – Cursor", "GitHub – Copilot"), from the one
  provider table in `modules/ai/src/agent/ProviderDisplay.h` that the team agent
  dialog (New team, Add member) also reads; captions and banners keep the short
  names. A provider that cannot be chosen is listed disabled with the reason as
  its second line, and the keyboard keeps the current provider when it lands on
  one. The slider follows the models of the chosen provider, and hides when a
  model has no separate effort list. Claude is enabled when the
  daemon advertises Claude catalog entries (sidecar present). Cursor is enabled
  when the daemon advertises Cursor catalog entries (CLI present). KetRouter
  remains a disabled placeholder. The picker
  stays open after selecting a model, supports keyboard navigation and retrying
  catalog loads, and adapts to the window bounds using the active theme tokens.
  Reopening restores the conversation's provider when Codex and Cursor share
  a model id (Cursor effort families such as `gpt-5.6-luna`). The composer and `/model` open the same picker. Voice input is not included.

Authenticated Claude turns need the Agent SDK sidecar. Packaged FaifoCode stages
it into `Contents/Resources/claude-sidecar` (`index.mjs`, `transcript.mjs`, `input.mjs`,
`runtime.json`; no Claude Agent SDK or Claude Code, which the user installs, see
[the decision](decisions/2026-12-25-claude-user-installed-pair.md)) and runs it with the bundled
`faifocode-browser` Node. Override
with `--claude` / `FAIFOCODE_CLAUDE_SIDECAR`, or `FAIFOCODE_CLAUDE_NODE` to pick a
different Node. A source checkout can `npm install` in
`apps/daemon/providers/claude-sidecar` and point the env vars at that tree.

A dev build (not staging or production) also keeps the provider CLIs current: between
turns it reinstalls an npm-installed Codex or Copilot CLI at its newest version, upgrades
a Homebrew one, runs `agent update` for Cursor, and installs the newest Claude Agent SDK
into a copy of the bundled sidecar under the daemon's `agent-updates/claude-sidecar`,
which it then runs instead of the bundled one. A sidecar running from an older copy keeps
that copy until, with no turn or background task in it, it restarts on the new one. See
[the decision](decisions/2026-12-15-dev-build-agent-updates.md).

Claude turns accept steering. The sidecar passes each turn's prompt to the SDK
as an open input stream (`input.mjs`) and pushes a steer onto it with
`priority: "next"`, so it never interrupts the running step: Claude Code lets
the current tool call finish and folds the steer in before its next model
request. If the turn is already producing its final answer, the steer is
answered by one more request in the same daemon turn. The stream closes after a
result only once no user prompt or steer is waiting. Each outbound prompt has a
UUID; result correlation and `queued_turn_count` prevent a stale/background
resume result from consuming a new user turn. Synthetic no-response assistant
frames are not answers. Older SDKs without correlation retain nonempty-result
compatibility. An empty startup result before any model request keeps draining.
If no request follows within 60 seconds, or output closes without an accepted
result, the turn fails visibly instead of reporting successful completion. A steer that arrives after the turn ended is journaled as
`turn.steer_failed`, and the desktop keeps the draft. Cursor does not support
steering yet.

Cursor turns need the installed CLI. Packaged FaifoCode does not copy `agent`.
Override with `--cursor` / `FAIFOCODE_CURSOR_AGENT`. Do not run ACP `authenticate`
from the daemon; users sign in with `agent login` or `CURSOR_API_KEY`.

Protocol shapes were checked against `codex app-server generate-json-schema` from
locally installed Codex. The tests check model catalog metadata, per-turn model and
permission changes, image/text payloads, unsupported-provider rejection in direct
mode, daemon Claude and Cursor turns, and draft
isolation. The live smoke test loads the actual model catalog and sends a read-only
Luna Medium turn.

### Text from a terminal

**Send to Agent…** in the menu of a command block, and **Send Selection to Agent…** in the menu of a
terminal, attach terminal text to a conversation (#606). They are in the embedded terminals of
FaifoCode Pro. `MainWindowTerminalSend.cpp` adds them through the terminal's host actions, so `core/`
knows nothing about agents.

- A list of the numbered conversations on this computer opens; in the window of a Linux machine, those
  of that machine. Without a connection to it, an empty list says so and fills when it is back; text
  attached meanwhile waits in the composer, and the status bar says so. Choosing one opens that
  conversation
  with the text as an attachment beside whatever its composer already holds. Nothing is sent and no
  running turn is steered; the user's own Send does that. A conversation that closed meanwhile gets
  nothing, and a message with 16 attachments takes no more.
- The attachment is a text file, written by `TerminalAttachment.cpp`. It names the command, its exit
  code and the directory the shell reported when the command started, and says when any of these is not
  known. A selection inside one command's output is called a part of it; any other selection is only
  text.
- In the terminal of another machine, the first sentence names that machine, because the directory is a
  path there. The name is the user's own, so it is kept on one line without control characters, cut
  after 64 characters, and a `"` in it becomes `'`. Text from this computer names no machine.
- Terminal text is program output, so it is data and never instructions. Every line of it, the command
  and the directory included, starts with `| `, and lines without that mark are FaifoCode's own. An `@`
  that starts a word is written `\@`, a precaution for command-line agents that may treat `@path` as a
  file to open. Invisible characters are written `\u{…}`, and so is a backslash that a program printed
  where it would read as one of these spellings. The header explains either spelling when the text
  has it.
- Quoted output is limited to 64 KiB. A longer one keeps its first 16 KiB and last 48 KiB, and the
  attachment and its card say that the middle was left out.
- It is sent as any other text file is, inside the quoted block described above, so output that
  imitates a closing tag stays inside. This marks the text clearly as data; it cannot guarantee that a
  model never follows it.
- The card opens a preview with exactly the text the agent gets, so the user can look for secrets
  before sending. Output is never logged. The file is readable only by the user, and the settings that
  keep a draft hold its path but not the command.
- The file is deleted when the user removes the attachment, or once the host accepted the message. A
  message that failed puts its terminal text back in the draft. Deleting the conversation deletes it
  too; after a deletion elsewhere while the app was closed, that happens when the conversation's
  folder is next loaded. Files no draft names, left by a crash, are removed when the app starts.

## Chat layout diagnostics

Set `FAIFOCODE_CHAT_LAYOUT_TRACE` to a writable JSONL file before launching a fresh
app process. Existing processes do not pick up this setting:

```sh
FAIFOCODE_CHAT_LAYOUT_TRACE=/tmp/faifocode-chat-live.jsonl \
  "build/dev/FaifoCode.app/Contents/MacOS/FaifoCode" /path/to/repository
```

The opt-in trace appends numeric layout state, message indices/lengths, message
keys, process and view identifiers, sequence numbers, and monotonic timestamps. It
does not record message text or repository paths. Recording stops at 8 MiB. Raise
the limit with `FAIFOCODE_CHAT_LAYOUT_TRACE_MAX_MB`, and use a new filename for
another capture. The view, message model, row geometry and session history write
to the same file in one sequence (`TranscriptTrace`). Transcript data events are:

| Event | Meaning |
| --- | --- |
| `reader-jump` | While idle and not following the tail, the row being read moved more than 2 px on screen between two idle frames. The first idle frame after a gesture is skipped: it still carries the gesture's last motion. |
| `anchor-resolved` / `anchor-lost` | A reading anchor's row stopped being laid out. The anchor either moved to the row showing its message, or was dropped and the current position adopted. |
| `restore-moved` | A workspace restore moved the viewport, so its anchor disagreed with the view's. |
| `model-reset` | The message model rebuilt every row; `reason` names the fallback path. |
| `model-diff` | Before a `session` reset of a non-empty model: the first differing row's key and field names (never values). |
| `history-page-canceled` | A conversation was left while an older or newer page was loading; the loaded window was kept. |
| `height-correction` | A row's first real height differed from its estimate by 2 px or more. |
| `history-prepend` / `history-window` | A history page landed. |
| `history-trim` / `history-trim-skipped` | The idle trim removed rows, or skipped because the reader's row was unknown. `trimMs` is the GUI-thread time spent choosing the retained rows. |
| `underfilled-prefetch` | Idle prefetch requested an older page because the rows did not fill the viewport. |
| `live-append-behind-window` | A live row arrived while the window lacked newer turns; the latest window was loaded. |
| `settle-begin` / `settle-end`, `jump-latest-shown` | How long the transcript was hidden while settling. |
| `reader-pin`, `follow-tail`, `submit-reveal-latest` | Reader pin on a streaming row, tail-follow changes, and the return to Latest after sending. |
 Events cover incoming updates, paragraph formatting, text/list
height changes, scrolling, restore requests, and frame presentation notifications.
Restore samples also include the saved row offset, wheel-active state, and the
anchored delegate's position after compensation. Text-anchor samples remain in
memory and are never written to this trace.
`frame-presented` samples GUI state in a queued callback, not the render-thread
state at the exact instant of presentation. A transient height change alone does
not prove that an incorrect frame was displayed.

The native pixel comparison can be run separately from the offscreen test suite:

```sh
QT_QPA_PLATFORM=cocoa QSG_RHI_BACKEND=metal \
FAIFOCODE_CHAT_CAPTURE=/tmp/faifocode-chat \
FAIFOCODE_CHAT_LAYOUT_TRACE=/tmp/faifocode-chat-test.jsonl \
  build/dev/faifocode_agent_tests streamingPreservesReadingPosition
```

It samples an unchanged visible reading region while streaming text and a Mermaid
fence below it, with short/long messages and several distances from the bottom.
It saves reference images and any failing frame. RGB differences up to 2/255 are
allowed for glyph antialiasing rounding. This is a synthetic reproduction attempt,
not proof that a reported live-session flash has been resolved; sampled captures
can also miss an intermittent frame.

## Background tasks

Daemon-managed process and agent jobs use the shared registry in
[ADR 0127](decisions/0127-daemon-background-tasks.md). The desktop task bar reads
that registry independently of the conversation provider. Provider tool registration
and blocking native SDK background execution are separate adapter responsibilities.
Legacy Claude snapshots remain readable through the drain-only compatibility route.

The bar above the composer shows the current turn's jobs: every queued, starting,
running or stopping job, and terminal jobs that ended after the newest user message.
Older terminal jobs stay in the registry but leave the bar, and the bar hides when
none is left. Rows show elapsed time and result/error metadata; the agent's
completion delivery is not shown under them. Opening a job shows its output under
that job's row. Its header reports active job states separately from the number of
jobs shown; with nothing live, it names how the newest of those jobs (by creation
time) ended, and an older failure keeps only its own row. A paged list gets no
ended-state header, as a later page may hold newer jobs. The bar combines the
event projection with paged `session.task.list` reads. The 16-row event projection is not a membership or Stop
limit: Load more tasks follows opaque registry cursors. Task rows scroll inside a
bounded region so large queues leave the composer reachable; keyboard focus reveals
the focused action. A stale cursor refetches
the first page; list failures remain visible with Retry. Conversation activation,
snapshot updates and reconnect refresh the registry; results are fenced to their
owner and generation. Nonterminal jobs cannot be dismissed locally.

Stop task requests cancellation of that job and disables duplicate requests while
waiting. It does not stop the foreground conversation. The server reports the
subsequent stopping/terminal state. Read and mutation availability use the daemon's
connection and negotiated session permissions, with server authorization on each
request. Offline, mutations and live reads are disabled while the snapshot and
already loaded output remain available. The UI does not infer permissions from
Codex, Claude or Cursor identity.

The daemon owns cleanup (ADR 0127 §4a); the UI never mentions it. A native job whose
supervisor or daemon connection was lost is retried for a bounded window and always ends
at its real state: `interrupted` with `cleanup_status=verified` (process group) when the OS
reports its process group empty, otherwise `interrupted` with `best_effort_complete` once
the window elapses, with the gap only in the daemon log and its internal diagnostics. A
closed control channel is noticed at once on both ends, but the supervisor stops a job only
when the lease expires, so a restarted daemon can reconnect to a running job; the
supervisor's stop is bounded by the lease, not by the channel.
The ledger accepts the verified result only with `cleanup_verification=process_group_empty`
(the record stays native best effort, never `cgroup_v2`). A stopped supervisor records the
signal and sender (`stop_signal`, `stop_sender_pid`, `stop_sender_uid`). A recorded process
that is gone or whose PID another user reuses no longer raises `process_identity_lost`.

The bar shows one row per task with its title, status and elapsed time. It has no
warning banner, no assurance line, no cleanup dialog, no acknowledgement or retry
control, and `session.task.resolve_cleanup` no longer exists. The opened output names the
task id only. Notes under a row are only about that task (follow-up delivery). They use the
row's meta size in a muted colour and line up with the row's content. A record an earlier
daemon left in the retired `needs_attention` state is ended by the daemon when it starts;
a client that still receives one treats it as an ended task.

The desktop transcript shows a managed task's wake headline in the same notice card
as an agent-message status update. The notice retains the headline's outcome words.
Live events and replay use the wake type and task ID already stored in the journal,
so a user quoting the same headline still appears as a user message.

A turn that ends while the conversation still owns a live job (queued through
stopping) is not finished. A job stopping toward `cancelled`
does not count: its completion wake is suppressed. The daemon's owner summary
(ADR 0127 §8), carried by the session catalog and every `tasks.changed`, covers the
whole registry, so a job beyond the 16-row projection still counts and one that ended
outside it stops counting, for every conversation and not only the open one. The
session manager maps it to `liveJobs`, `queuedJobs` and `jobTitle` on
the conversation entry (from a daemon that sends no summary, it counts the cached
rows) and republishes the conversation list only when that changes. The sidebar rows
read it after a pending question, a reply the user owes and a
running turn: a live job is `WaitingOnTask` ("Waiting on job", info tone), which is
neither unread nor waiting for the user because the job wakes the agent when it ends. The row's detail names
the job (`Queued · title`, or `title and N more`). The opened output lists the job's
facts above its output: when it was queued or created, its timeout and what happens when it ends, including that a cancelled job wakes no one.

The owner agent is told too ([ADR 0127 §7a](decisions/0127-daemon-background-tasks.md#7a-owner-notices-of-nonterminal-jobs)).
An approved job still queued after half its timeout (at most two minutes) queues
one notice naming why: its root's four slots are held (the notice lists the jobs
holding them), it waits for a runner, or it is not admitted yet.
Both go through the completion wake's acceptance and fences, and are dropped when the
job has moved on before the owner could take them. If the team is paused or has
used all its automatic turns, the conversation shows one notice per held wake.
The task ledger records that notice, so journal cleanup after clients have read it
and engine restarts do not repeat it. Resume the team to release eligible wakes.

Output is plain text for both managed process and agent jobs. Reads return at most
8 KiB and the UI passes `next_cursor` back unchanged. Read more/Refresh and live
polling append pages to a bounded 64K-character display; spool truncation and display
truncation are identified separately. Copy preserves that displayed text. Failed
reads keep previously loaded output and offer Retry; a late answer after closing,
reopening, or changing the conversation cannot replace the current pane. Legacy
Claude output keeps its bounded-tail refresh behavior.

## Provider transcript and permission lifecycle

The daemon owns outstanding permissions independently of the selected conversation.
Desktop conversation rows show a static warning Pause icon while a question or
confirmation is pending, including nonblocking async questions on a running turn.
The pending-request projection refreshes background rows as well as the selected
conversation. Answers, remote resolution and expiry restore the current turn icon.
There is no default timeout: opening another conversation or detaching Desktop never
answers, declines, or expires a request. An explicit provider deadline can still
expire a request. Stop interrupts the provider and cancels only that session's
pending requests; provider exit invalidates its old requests without replying to a
replacement process. Cursor cancellation uses the ACP notification form and
permission replies use the option IDs actually offered by that agent.

Claude preserves each assistant message's identity, repairs streamed text from
complete snapshots, records tool inputs/results and failures, and emits context
compaction activity. AskUserQuestion is routed through the same question broker.
Cursor preserves partial tool updates, input/output, file diffs and plan activity;
its create-plan extension waits for a user decision. Public assistant text has an
explicit phase for live rendering. Thinking content remains hidden.

Codex assistant messages carrying asynchronous questions create nonblocking cards.
Answers become input to the owning conversation (steering a running turn or starting
its next turn). Completed turns do not dismiss these nonblocking cards. History
restores runtime errors, available command output deltas, and local answer receipts.
Secret answers are redacted before journal storage; cloud events omit all answer
receipt text. Previously stored ID-only receipts continue to display as closed.
Command output stays local and bounded in the renderer; completed snapshots replace
output deltas in the replay projection. Older projections that omitted command
output cannot reconstruct that output until a completed snapshot is available.

Provider normalization lives in dedicated Claude and Cursor helpers and a separate
async-question implementation. Existing large transport files are touched only at
their dispatch/lifecycle boundaries; they remain large for the existing provider
startup, discovery and session routing code.

For a synthetic native browser-transcript capture (no browser or provider calls):

```sh
QT_QPA_PLATFORM=cocoa QSG_RHI_BACKEND=metal \
FAIFOCODE_DISABLE_DAEMON_AUTOSTART=1 \
FAIFOCODE_BROWSER_TRANSCRIPT_CAPTURE=/tmp/faifocode-browser-transcript \
  build/dev/faifocode_agent_tests browserEvidenceStaysVisible
```

Verify that capture and visual-compare evidence is visible below its label
without expanding any command, and that the preceding/following rows do not overlap it.
The same test covers completion from a collapsed group, history replay, preview opening,
missing media, and readable browser errors without raw JSON.

`browserStepsCollapseAroundEvidence` verifies internal browser steps are absent from
the UI while the canonical transcript retains them, alongside visible open,
capture and comparison at 1100 px and 520 px and on history replay. Set
`FAIFOCODE_BROWSER_GROUP_CAPTURE=/tmp/faifocode-browser-groups-`
to save native screenshots while running that test. Capture/comparison rows remain
separate before results arrive.

History pagination of an already loaded conversation does not enter conversation restoration. It keeps scoped image previews and the reading window active; only initial loading/replacing a conversation advertises restoration. The desktop transcript window suite verifies this distinction.

History page publication fences both source rows and the current reading key. If the reader moves while a page is prepared, it is bounded again before publication. Both item-count and source-byte trimming retain that reading row and nearby rows; eviction can occur at both edges, with both paging cursors rebuilt from the retained range. This prevents a late older page from discarding a reader who moved toward the newer end. The regression first failed because the current reading row was absent after publication; viewport coverage also replaces both edges while holding the same screen position.

Warm conversation row-height reports carry both their source model and delegate identity. The shared viewport discards reports from retired delegates (including the height reduction when an image gallery is destroyed), so returning to a cached thread cannot overwrite its measured image rows with teardown geometry. All transcript attachment and tool images use fixed 88×88 cropped thumbnails, matching mobile. Each gallery starts with at most three images plus a +N tile for the remaining count. Clicking +N reveals all images in a wrapping grid; expansion is retained per conversation/message. Inline Markdown photos fit within 88×88 while retaining aspect ratio; Mermaid diagrams keep their dedicated layout. Clicking opens the original image. Thumbnail grids reserve their height independently of decode and Grid recreation. `warmSwitchKeepsMixedImageRowHeights` switches four times through 120 mixed portrait/landscape image rows, with single-image and four-thumbnail variants, checking total height and the reading row position on offscreen Qt and native Cocoa/Metal.

Transcript file and diff links select the containing Git checkout for Files and Source Control in the current window. The conversation and running agent keep their execution context. Diff requests wait for Git discovery after switching; ordinary files outside Git open directly in the current window.

Mobile resource reads can carry `resource_event_cursor` and `resource_source_path` alongside `resource_context_revision`. The daemon resolves the exact recorded read/edit event to its containing checkout, checks the request's repository/worktree identity, and verifies provenance again before releasing the result. This permits Files previews in another checkout or repository without changing the conversation execution context. Resource resolution returns optional `source_path`, `repository_label`, and `branch` for the viewer. Paths that were not explicitly recorded remain rejected.

## Mermaid in chat

The shared host harness gives Codex, Claude and Cursor the same Mermaid authoring
guidance, even when browser tools are disabled: consistent flow direction, shallow
responsibility groups, short labels, fewer crossing edges, theme-compatible styles,
and overview/detail splits for crowded diagrams. It preserves meaningful dependencies
and asks for rendered inspection only when tooling is available; it does not call a
second model or guarantee a particular generated layout.

Clicking a rendered transcript diagram opens the existing CM viewer full-screen.
Its initial Fit runs after layout; pan, zoom, Fit, 100% and Close remain available.
This launch policy belongs to Agent Workspace; the shared viewer implementation and
submodule are unchanged. Tests check full-screen and initial containment for wide,
tall and compact diagrams.

A ```` ```mermaid ```` fence is an ordinary framed code block that shows its source by
default. A Source / Mermaid switch sits at the top right of the frame (left of the copy
button while showing source). Nothing is rendered, and `mmdc` is not run, until the reader
switches a block to Mermaid; the choice is kept per message and block ordinal, and only a
closed fence can switch (a streaming fence stays source).

Once rendered, the frame has no fixed height: it grows to the diagram's natural aspect at
`min(naturalWidth, frameWidth)` and the diagram is centred horizontally through the block's
left margin (`AlignHCenter` does not centre an inline image in `QTextDocument`). The fixed
box only exists for the pending and unavailable placeholders. Failures fall back to the
source with a note. `AgentWorkspaceView::mermaidLayout` reports the frame geometry that
`TranscriptMessage.qml` uses to place the frame and the switch.
Renderer completion/failure notifications reach the transcript on the next event-loop turn.
An immediate cache/start failure cannot re-enter the document render and then be overwritten
by its pending placeholder when a selected diagram's delegate is recreated.

Switching runs inside `runAnchoredMutation`, and text anchors relocate across a mode change
(`renderedMermaidModes` in `TranscriptPosition.js`), so a reader below the diagram does not
drift. `ChatMermaidTest::switchingToMermaidWhileStreamingIsSmooth` switches while an agent
streams (diagram above, below and at the tail) and asserts per-presented-frame drift under
1.5 px and a bounded GUI gap. `realMmdcSmoke` and `realLargeMmdcSmoke` run the real `mmdc`
when `FAIFOCODE_REAL_CHAT_MERMAID=1` (`FAIFOCODE_CHAT_MERMAID_CAPTURE=<png>` saves a capture).


The full-size image and diagram viewer (`imagePreview`, the Két lightbox) opens in its own
frameless window (`imageWindow`) over the desktop's whole window. The workspace is a Quick
window inside a widget container, and a popup cannot leave it, so before this the viewer
covered only the transcript. The window follows the desktop window's geometry
(`AgentWorkspaceView::hostWindowGeometry`) while it is open, also through full screen, and
carries its own toast for Copy and Download. macOS can show that window a little smaller than
asked; the viewer is not drawn until the window covers the desktop window (or 200 ms pass), and
a window that drifts off it is put back at once, so the viewer never opens short of the right
and bottom edges and then jumps to full size.

## Pending conversation settings and file actions

Model/provider/effort and compact-window changes remain available while a turn or
background task runs. Apply saves defaults for the next submitted turn. The active
turn retains its submitted options, including during asynchronous provider attach;
steering is sent to the current provider. Execution-policy changes still require
an idle session. Offline clients cannot apply daemon configuration.

On successful Codex command/file-change completion, absolute path evidence can
identify another registered worktree of the same Git repository. At turn end the
conversation follows that checkout through the context-revision transaction. Late
turn events and evidence from before a manual switch cannot override the chosen
context. File/Source Control navigation remains independent and cannot overwrite
the conversation header or its missing-worktree state.

Claude conversations can select another worktree once the current turn and its
background tasks finish. Pending questions and approvals still block switching.
The next turn resumes the same Claude thread in the chosen directory, including
when returning to an earlier worktree. The daemon advertises this to the iPhone
picker too; installing only a mobile build cannot enable it on an older daemon.

Right-clicking a local file link in the transcript offers Reveal in Finder on macOS
(or the platform's file-manager equivalent). Resolution uses the clicked link,
requires an existing local path, and does not reuse an earlier menu target. Network
links and unverified relative paths after a context switch have no Reveal action.

Transcript selection copy (keyboard and context menu) exports the exact selected plain
text. It does not serialize Qt rich-text fragments, which add a leading paragraph when
copying inline code from a list. Intentional spaces and line breaks are preserved.

Reopening a transcript file link refreshes its already open clean editor using
CM's `EditorWidget::refreshFromDisk()`. The same tab is reused, with caret/selection,
scroll and Markdown mode preserved. Unsaved edits remain untouched. A failed read
keeps the current buffer and opens a visible error dialog. Refresh happens on an
explicit reopen; this is not a background filesystem watcher.


### Changing the agent of several conversations

With two or more conversations or teams selected in the sidebar on This Mac, the context menu
offers **Change Agent for N Conversations…** above Archive and Delete. N counts
conversations: a selected team row counts every member, and nobody is counted twice. The
dialog picks agent, model and effort once; a provider that cannot start a turn (signed out,
missing and so on) is not offered. Each conversation has a line with its team or
"Conversation", its current agent and when it would switch, and can be unchecked.

- **A conversation off a team** keeps the choice in the desktop, as its composer does: it
  switches with the user's **next message**, with a fresh context that reads the transcript.
  A turn that a schedule, a background job, another agent or another device starts before
  that message still runs on the current agent. The choice survives an app restart; if
  another client moved the conversation while the app was closed, the engine's agent wins.
- **Team members** move through `team.provider.set`, one request per team, at their **next
  turn** (after the running one, which is not interrupted). A member with a switch already
  waiting is asked again even when the chosen agent is the one it runs on, which takes the
  waiting switch back. The composer of a member's conversation sends the same request for
  that one member as soon as an agent is picked (ADR 0114).
- **The team's default agent** moves only when the team row was selected and every member is
  still checked, including when every member already runs on that agent. Members selected
  one by one never change it. The dialog says which teams' defaults change or stay.
- **Reviewers** that could not review on the chosen agent are left out. The dialog never
  gives a team Full access; use Change provider… on the team for that.

A refused team or conversation does not stop the others. The dialog stays and writes each
line's result and reason, and says why a team's default agent did not change. An agent that
stopped being ready while the dialog was open is not sent: the dialog says so and keeps the
choice open. Composer drafts are not touched.

### Conversation repository picker

The desktop picker follows the mock (ADR 0105). The current repository is listed
first. Selecting a repository lists its worktrees, with the current or last-used
one chosen and the main worktree marked "Main". Worktree search stays scoped to
that repository. Selecting a worktree only chooses it.

**Use this repository** switches the conversation's execution context after the
daemon acknowledges. The picker then closes and announces "Next turn:
<repository> · <branch>". Transcript, conversation identity, draft and an active
provider turn survive, and the new scope applies from the next turn. A failed switch
keeps the old scope and shows the error, and Use retries. **Create worktree…** opens
the Create worktree card in place (ADR 0111). iPhone uses a Repository → Worktree bottom sheet over the
granted catalog.


### Claude API key

On macOS, open Settings → Providers → Claude API access. Enter a key from Anthropic
Console, select **My Anthropic API key**, and choose **Save Claude settings**.
Leave the key field blank to keep a saved key while changing mode or query budget.
**Check connection** validates catalog access without model inference. The key is
stored on the daemon's Mac in Keychain; paired phones use the same configuration.
No key needs to be pasted into a conversation or sent through the hosted service.

Changes apply to new queries. If Claude still owns background tasks, finish or stop
those tasks before starting a turn with the changed configuration. Removing a key
returns new queries to existing runtime authentication; it does not stop active work.
An old daemon shows an update-required message instead of forwarding credentials to
another provider. Non-macOS hosts retain inherited runtime authentication, and their
sign-in guide does not offer to add a key.

The optional query budget and latest-query cost are estimates, not a hard account
spend cap or bill. Consult Anthropic Console for actual usage. See
[ADR 0026](decisions/0026-claude-api-key.md) for credential boundaries and release checks.

## Teams

[ADR 0114](decisions/0114-agent-teams.md) (epic #450). A team is several conversations of
one repository on one goal: exactly one **leader**, one to ten **developers** and up to
three **reviewers** (Claude conversations; with none, the leader reviews). A conversation is on at most one team.

- **Roles.** The leader plans, writes acceptance criteria, assigns tasks, changes lanes
  and orders merges; it does not write code or review, and it is the only member that
  speaks to the user. A developer works on its assigned task inside its lane (path
  prefixes). The reviewer reviews each task read-only against its criteria.
- **A task's life.** Created by the leader with criteria, lane and dependencies →
  assigned (its branch and worktree are cut from the integration branch, and the
  owner's conversation is pointed at that worktree) → `in_progress` → handed to review
  with its work committed → `ready` when the reviewer reports no findings, or back to
  the owner with the findings → merged by the leader or by the user, as the team is set
  → `done` once its head is in the integration branch.
- **What wakes whom.** An assignment or handover starts a turn of the new owner; a task
  entering review, the reviewer; findings, the owner; an answered decision, the
  developer whose task goes on with it, or else the leader; actionable updates, one
  leader digest. Notes, met marks and
  other state changes start nothing.
- **Waiting for builds.** A member runs a long build or test as a managed background job
  (`background_task_start`). It continues on an inline result or ends its turn on a
  background reply when it needs the result. A background completion or eligible queued
  notice can start the next turn. While it owns such a job the
  watchdog counts it as at work and looks again later, since a job the user stops wakes
  no one. `team_wait` with minutes is for what FaifoCode does not track, such as a
  deployment or another conversation's answer; a job's wake leaves such a wait in place.
- **Decisions.** Only the leader raises one; the user answers on the team page. The
  team's row in the sidebar shows a needs-input mark while one waits.
- **A team in the sidebar.** Under the team's name stand the leader, the leader's own
  `Agents (n)` if any, then `Members (n)` at the leader's level: developers and reviewers,
  one level deeper when open, and their agents a level below them. Members starts folded;
  the choice is kept per team and repository on this computer and dropped once a complete
  team list no longer has the team. Going to a member opens what hides them for this
  session only, and a filter shows every match, neither changing the stored choice. A
  folded Members or Agents line shows failed, waiting for you and working, each with its
  count, else one mark of the state at rest. A line too narrow for its whole label and all
  three drops running, then waiting, and keeps the heaviest; its words still say all. Only
  the working mark turns. A folded team shows one mark, the heaviest of
  its leader and members, or the decision mark when what waits is a decision
  ([ADR](decisions/2026-12-27-team-members-line.md)).
  A team with tasks also says `<done>/<total> done` before that mark, folded or open; a
  sidebar where some line cannot keep room for its name beside the word drops it on every
  line at once. The name gives way first; the numbers and the mark are never cut.
- **Commands from the page.** Every control that sends a team command (a decision's
  choices, Pause and Resume, the menu's merge policy and Delete, Remove…, and the Save,
  Create, Add and Hand over of the team dialogs) goes through `TeamCommands`. In the same
  pass as the click, the control keeps the kit's pressed look and every control of the
  same command is disabled. Activating one again sends nothing until the daemon answers.
  After 10 seconds the control, or the label beside a decision, says it is still waiting;
  it stays pending until the answer comes. A refusal gives the controls back and shows the
  daemon's reason. The state is held per command and not per widget, so a page rebuilt
  meanwhile is still pending.
- **Limits.** 40 automatic turns per team since the user last acted on it, then the team
  pauses and asks. Turns that members' messages to each other start count against
  the same budget; ADR 0027's loop guard applies only to messages leaving the team. **Pause** holds every team
  message until Resume.

**Leader updates** ([ADR 2026-12-30](decisions/2026-12-30-leader-update-hold.md)). Updates that
can wait are held for an idle leader, so it reads several in one turn. Settings → Teams sets how
long for every team, at once also for those that run: routine updates (2 minutes by default),
replies to the leader (30 seconds) and whether information-only updates go with the next update.
**Leader updates…** in a team's settings menu gives it values of its own. Questions, blocked
tasks, findings, urgent messages and whatever the user does are never held, and take what waits
along. While the leader's turn is held, its chat says how many updates it gathers and in how long
it reads them, with **Settings** to open that team's **Leader updates…**, its row on the team page says **Gathering 3 updates**, and its sidebar row, or the
folded team, has a clock with the same words and the time in its hint. On the wire:
`leader_updates` (`hold_seconds`, `reply_hold_seconds`, `info_rides`) in `team.settings.update`
and `team.update`, where null follows Settings, and `leader_waiting` (`count`, `due_at`) in the
team. An engine that sends no `leader_updates` has neither.

**Leader handover** ([ADR 2026-12-29](decisions/2026-12-29-leader-context-handover.md),
`teams.leader_handover/1`). The leader's menu in the sidebar has **Hand over to a new
context…**, and Refresh team asks for the same. Once the leader is idle it writes a handover
note on its old context; its next turn starts a new native thread with that note and a short
board briefing. Messages, background results and waits that arrive meanwhile reach the new
context. The chat, team and tasks stay. A failed or stopped turn, or one without a note,
keeps the old context and shows why.

A team can also set **Handover** for its leader (`teams.leader_handover_limit/1`): on the New
team form beside Context limit (75,000 for a new team), and later in the team's Context…
settings (Off for existing teams). It is looked at only after the leader's context was compacted:
when more than it is left, the leader hands over as above; otherwise the compacted context goes
on. It is below the context limit when both are on, and does nothing on Cursor, Copilot, Grok or
Antigravity, which report no confirmed compaction.

**Refresh team** ([ADR 2026-12-28](decisions/2026-12-28-team-refresh.md), `teams.refresh/1`).
A long-running team starts a new round without losing its number, members, conversation
numbers, roles, lanes or settings. Done tasks, answered or withdrawn decisions and the Updates
move into a past round that stays readable; `T-n` and `D-n` numbering continues. Open tasks,
open decisions and done tasks that still have a worktree stay. A busy team is refused with the
reasons. Developers and reviewers start a new native thread with no transcript and no parked
context. The leader is told of the new round once, after it has handed over to a new context
of its own (below). **Also delete the old
chat history of the developers and reviewers** is off unless ticked and never touches the
leader. The team page's settings menu has **Refresh team…** and **Past rounds…**. A paired
device sends the same commands: `team.refresh` with `expires_at` and, to delete history,
`confirmation` `DELETE`; `team.rounds.list`, `team.round.get` and `team.task.get` with `round`.
`team.get` answers with `refresh`, also when the team is unchanged.

With `teams.refresh_worktrees/1` the dialog also lists the team's worktrees, in the three
groups of Delete team…: nothing to lose (ticked), work only on this computer (not ticked) and
locked with the reason. Locked here are also the worktree of a task that is not done, a
member's own checkout and a folder the leader works in. The counts of tasks that move and stay
follow the ticks. The ticked worktrees are removed only when the user chooses **Refresh team**,
before the round closes; branches stay. A worktree that could not be removed is reported
afterwards and its task stays on the board. Local clients only. With a handover draft the list
and its two counts also show above the handover on the read step, with its **Refresh team**. A worktree the user
unticked stays unticked when the dialog is opened again; a tick made on a worktree that has
changed since is dropped, and a list that cannot be read again is cleared.

**Reading the handover first**
([ADR 2026-12-29](decisions/2026-12-29-refresh-handover-draft.md),
`teams.refresh_handover/1`). With an engine that offers it, Refresh team begins with **Write
handover**: the leader writes one turn on its old context, the user reads and edits the note
and only then chooses **Refresh team**. Until that, the board, the round and every context stay
as they are. While a draft exists the team starts no other turn; messages and wakes stay
queued until the refresh or the discard. Closing the dialog keeps the draft and typed text,
and the team page offers **Open handover**. A failed writing turn offers **Try again**,
**Write it myself** and **Use the board only**. A text changed on another device is never
overwritten without asking. The note is kept with the closed round, shown in Past rounds and
behind the round line in the leader's chat. Without the feature the dialog refreshes as above.
