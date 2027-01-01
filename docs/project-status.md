The unreviewed transcript UI layer consumes kit bubble, Markdown and code recipes,
syntax colours and gallery geometry. Journal-dated user messages show day dividers;
legacy undated messages do not. Streaming, original-source copy, local links,
image viewing and Mermaid remain on the existing document/virtualization path.
This is implementation evidence, not native acceptance or release completion.

# Project status

The Lite model layer adds recipe-based Explorer/Git rows, Git decorations, inline file/folder creation, stage/unstage and commit-staged actions, and independent embedded terminal tabs. Markdown headings/code use the kit recipe and bundled mono preference; new preview defaults are 15/26 px while saved overrides remain intact. Git action failures stay visible and preserve the commit message. These changes are part of the unreviewed UI stack, not a released acceptance claim.

The UI stack now composes shared pane headers, find controls, Quick Open, Markdown mode switching, Settings controls and core confirmation dialogs from faifo-qt. Quick Open retains fuzzy ranking and keyboard paging; Settings applies every change as it is made, with Restore defaults and extension pages (ADR 0103). Core synchronous document commands use a kit Dialog adapter that returns the existing explicit choices; dismissing it returns Cancel. The broader UI migration and later native acceptance remain open.

This file distinguishes current code from target architecture. Update it when a
milestone changes state.

Relay probe: `faifoctl probe http|ws` measures DNS, TCP, TLS, first-byte and total time of HTTP
requests (HTTP/1.1, minimal h2), and a WebSocket's upgrade, ping round trips, idle life and
drops, with JSON-lines and summary output (`docs/relay-probe.md`). It takes the endpoint as an
argument, sends at most one request per second and is tested on loopback only; it has not been
run against a real relay, and the relay's WebSocket authentication scheme is assumed to be a
bearer token.

Tombstone catalog hardening (ADR 0091) adds bounded, opt-in keyset pages and
revision-fenced shared transport consumption by Desktop refresh and
`faifoctl sessions`. Concurrent mutation/reopen invalidates a cursor; retries
are capped and CLI history is spooled privately. Legacy catalogs exceeding the bounded
response return an explicit upgrade error. This is backend/transport work;
live-catalog bounds and the remaining #68 acceptance gates stay open. Incremental discovery now requests only live sessions
(ADR 0092), avoiding tombstone walks and repeated deletion signals. Full refresh
and CLI retain complete reconciliation; older daemon replies remain compatible.
The live catalog is now paged too (ADR 0131): an install with thousands of
conversations used to exceed the 1 MiB frame and list none. Desktop applies a
catalog with one settings write and one list update per workspace; Control v2
clients still read an unpaged catalog.

OS credential storage (ADR 0130) replaces the Control credential file with a
transactional Keychain/Secret Service record and verified legacy-file migration.
Unavailable storage fails closed. Native/fake fixtures are implementation evidence;
Linux store policy, signed upgrade prompts and platform release acceptance remain open.

## Implemented

- The daemon has local repository fact enrollment, preview, version approval and disable
  controls. Temporary Git fixtures cover linked checkouts and source invalidation. The
  Codex dispatch checks approved facts and exposed windows. Live Codex remains at local preview
  while complete envelope bounds are unavailable.
  [Repository facts](repository-facts.md)

- Repository prefix and private memory has a daemon-side optional context budget
  and reservation journal. Focused fixtures exercise the Codex occupancy and
  cumulative counters, explicit recall priority, concurrent reservations, and
  recovery in the original native window. This accounting component adds no model traffic.

- Shared About now exposes build-time source revision/public source and installed
  license/notice access, with explicit missing-file and dirty/unknown-source states.
  Offline Qt tests cover edition/platform layouts, keyboard actions and live theme/
  zoom geometry. Final per-platform artifact and licensing acceptance remain open;
  see `artifact-inventory.md`.

- Lite editing basics: Toggle Block Comment, Indent/Outdent Line, Copy Line Up/Down
  and Insert Line Above/Below; Auto Save, and trim trailing whitespace and insert a
  final newline on a manual save (all off by default); indentation detected from the
  file, shown in the status bar; the last session's folder, tabs and carets reopen at
  launch; Close Tabs to the Right, Close Saved Tabs, Copy Path, Copy Relative Path and
  Reveal in Explorer on a tab; Copy Relative Path in the Explorer; `!` exclusion globs in
  Search; Discard Changes in Source Control (a new file goes to the Trash). The Pro
  window's menus do not have these commands yet.

- Lite editor, second round: Git change bars in the gutter (against the staged copy,
  updated as you type); hot exit, on by default, keeps unsaved and untitled tabs across
  quit; preview tabs from Explorer single clicks; Explorer drag and drop, Copy, Cut and
  Paste of files and folders; Edit › Keymap with FaifoCode, VS Code, Sublime Text and
  JetBrains presets. The Explorer changes reach Pro as well; the rest is Lite only for
  now.

- The desktop brands are **FaifoText** (Lite), **FaifoCode** (Pro) and
  **FaifoTerm** (standalone terminal). On macOS their bundles are
  `FaifoText.app`, `FaifoCode.app` and `FaifoTerm.app`. Bundle IDs, settings
  identities, credential storage, protocols and Linux package/launcher IDs
  retain their existing values. See the [release upgrade steps](release-process.md#desktop-rename-and-upgrades)
  for the old Lite bundle that also used `FaifoCode.app`.
- Linux Pro build-only AppImage/deb assembly uses native Ubuntu 24.04 Docker
  recipes, Qt/QML/WebEngine deployment, bundled browser/sidecar runtimes, fixed
  production build identity, checksums and an SDK-free offline smoke. Both amd64
  on the Linux build host and native arm64 on the GitHub Ubuntu ARM runner have
  passed actual AppImage/deb smokes; ARM run 43395056220 is recorded engineering
  evidence. The reusable jobs run only through the normal promotion/release
  build workflow, not integration PRs (ADR 0030). Release signing and the
  dependency source/notice audit remain publication gates;
  see `linux-desktop-packaging.md`.
- The Linux desktop app runs on X11 (XWayland first) or as a native Wayland client, keeps one running app per
  profile and display, shows waiting conversations on the taskbar, and uses the desktop's
  file dialogs where a portal offers them. Its main window draws one 44-point band in place of the
  title bar and menu row, as on Windows, with the window buttons where KDE or GNOME has them
  ([architecture](architecture.md)); `FAIFOCODE_SYSTEM_TITLE_BAR=1` keeps the system's title bar.
  Checked by hand on KWin 6.7 (X11, XWayland and Wayland) and GNOME Shell 46 (XWayland and
  Wayland), at 100% and 150%, and on two KWin screens with one at each scale. Other compositors,
  touch and the window menu on a right click of the band (which does not open) remain unchecked
  or missing.

- Appearance mounts a searchable canonical scheme library with source labels and
  swatches, local import variant/review/preview, export, duplication and deletion.
  Preferred system variants and the Lite/Pro keyboard picker use the live selection
  API. This team branch is pending review; it is not a released acceptance claim.

- The color-scheme catalog embeds the original two Két defaults plus eight
  attributed MIT/Apache-2.0 conversions from pinned official upstream sources.
  Built-ins are read-only, have offline completeness/contrast tests and a
  reproducible importer command with saved reports. App-wide custom-color
  application uses the integrated ThemeManager adapters described below.

- Color-scheme selection now has revisioned persistence, one-time legacy migration,
  local preview/commit/cancel, independent system preferences and asynchronous
  snapshot preparation. Main-window editor/terminal/diff adapters preserve their
  existing buffers and sessions. Pro chat/preview and FaifoTerm consume
  the same snapshots; Mermaid caches capture scheme colors without rebuilding
  unchanged Markdown. Targeted offscreen checks and native DELL Light/Dark
  comparisons cover this integration (T-5); broader release acceptance remains
  separate.

- JetBrains import converts bounded local `.icls`/editor XML, UI `.theme.json`
  and plugin JAR data into canonical variants with explicit approximation and
  omission reports. It does not execute plugins or install/activate schemes.

- VS Code import converts local JSON/JSONC and VSIX theme variants with bounded
  includes, tmTheme data, explicit workbench fallbacks and shared-role syntax
  approximations. Semantic colors remain metadata; extension code never runs.

- JetBrains import converts bounded local `.icls`/editor XML, UI `.theme.json`
  and plugin JAR data into canonical variants with explicit approximation and
  omission reports. It does not execute plugins or install/activate schemes.
- Canonical `.ketscheme.json` v1 color schemes have strict RGBA parsing, structured
  diagnostics, unknown-data preservation, complete built-in inheritance, embedded
  light/dark palette snapshots and an atomic local catalog (ADR 0121). Importers,
  selection UI and consumer adapters are tracked separately.
- JavaScript/TypeScript highlighting tells declaration words (`const`, `function`,
  `interface`, `async`) from control keywords and colours built-in types such as
  `string` and `Record` as types. The `declaration` syntax role falls back to the
  scheme's own keyword style, and the VS Code importer maps `storage.type` and
  `storage.modifier` to it. ADR 0136 proposes tree-sitter highlighting with Lexilla
  as the fallback.
- Editor hover (ADR 0137) works for TypeScript and JavaScript without a language
  server. Resting the pointer on a name shows, from the live buffer, the declaration
  as written, its doc comment (JSDoc tags as Markdown) and its type annotation; a
  parameter shows `(parameter) name: type` and its `@param` text. Parameters and their
  uses are coloured with the new `parameter` role. An imported name (or `ns.member` of a
  namespace import) shows the declaration and doc comment its module exports, with the
  module's path (ADR 0138): the import is resolved as the compiler does (tsconfig
  `paths`, workspace and installed packages) and the module's exports come from a
  per-user SQLite store keyed by file content, filled as hovers need it. A lookup takes
  0.03 ms at the median and 1 ms at the 95th percentile when it parses the module first;
  every file of a 7,600-file worktree takes 6.3 MiB of store, a second worktree on
  another commit 2.2 MiB more. Inferred types, `node:` built-ins and packages that are
  not installed get no card; project indexes (SCIP) and `tsserver` were measured and set
  aside (ADR 0137). Not yet: other
  languages, and the imported built-in schemes' own parameter colours (they fall back
  to `variable`). Measured on the macOS build machine, Release, for a 1 MiB file of
  8,685 functions: parse 120-133 ms, one-byte reparse 5-16 ms, hover lookup 0.3-0.5 ms,
  first module-level lookup 0.3 ms, colouring a 4 KB window 1.1 ms. A file whose parse
  runs over 250 ms keeps no tree. A tree takes about 45 bytes per source byte: 0.7 MiB
  for a 10 KiB file, 4.5 MiB for 100 KiB; 20 buffers of 100 KiB add 124 MiB and 0.5 s
  to open and style, against 34 MiB without a tree.
- In C-family syntaxes the syntax library places identifiers by their neighbours
  (calls and definitions as `function`, members as the new `property` role, PascalCase
  as `type`, ALL_CAPS as `constant`); parameters and other locals stay `variable`.
  The VS Code importer ranks token rules as TextMate does for one representative scope
  per role, and VS Code Dark 2026 / Light 2026 replace the bundled Dark+ / Light+.

- GitHub Copilot daemon foundation (ADR 0120): the user-installed CLI runs as
  `copilot --acp --stdio` through the shared ACP engine. Executable overrides,
  streamed turns, cancellation, bounded request deadlines and explicit sign-in
  failures have deterministic fake-process coverage. Turn-bound one-time approvals
  and host Browser MCP setup/routing/cleanup also have fake-process coverage;
  unverified Copilot MCP identities still require approval. Model discovery uses
  bounded, cached ACP session catalogs and a provider-default fallback; explicit
  selections are confirmed before prompting. Authenticated Copilot behavior
  remains unverified.

- Google Antigravity provider: the user-installed `agy` runs as `agy acp`
  through the shared ACP engine, signed in and metered by the CLI itself.
  Models come from `agy models` with effort variants grouped into one family
  and selected through ACP config options; Ask for permission and Full access
  map to its `default` and `auto` modes, and it offers no read-only mode. The
  desktop lists it with the other providers, in teams too. Fake-CLI coverage
  only; authenticated prompts have not been run in tests. Until the hosted
  service accepts the provider id, the phone shows those conversations as Codex.

- Grok Build provider (ADR 2026-12-25): the user-installed `grok` runs as
  `grok agent stdio` through the shared ACP engine, listed with the other
  providers and in teams. Fake-server tests and loopback runs of the pinned npm
  program only; sign-in, the account's model list and real turns are unverified.

- Cursor is retired in the first release (same ADR): not offered, and a new turn,
  conversation or member on it is refused as `provider_retired`. Older
  conversations stay readable.

- Bounded team messages (ADR 0115):
  - A message too large for one frame becomes a failure of its request, or a
    `truncated` event; the client keeps its connection.
  - `team.list` and `team.changed` carry only the members.
  - `team.get` carries a summary without history, plus the newest 50 Updates.
  - History, older Updates and decisions come page by page.
  - The sidebar keeps a team's members together while the daemon reconnects.
- Refresh team (ADR 2026-12-28, `teams.refresh/1`): implemented in the daemon and the
  desktop, pending review. Done tasks, closed decisions and Updates move into readable past
  rounds, developers and reviewers start with a new context, the leader hands over to one, and
  deleting the others' old chat history is optional and off by default. Paired devices have
  the commands and shared fixtures; their screens are built outside this repository.
- Removing worktrees with a refresh (`teams.refresh_worktrees/1`): implemented in the daemon
  and the desktop, pending review. The refresh dialog lists the team's worktrees and removes
  the ticked ones before the round closes. Local clients only.
- Leader updates (ADR 2026-12-30): implemented in the daemon and the desktop, pending review.
  What can wait for an idle leader is held and read in one turn; Settings → Teams and each
  team's menu set how long, and the chat, the team page and the sidebar say that it gathers.
  Paired devices show none of it.
- Leader handover (ADR 2026-12-29, `teams.leader_handover/1`): implemented in the daemon and
  the desktop, pending review. The leader writes a note on its old context and continues on
  a new one, from its sidebar menu or with a team refresh. Local clients only. A team can
  also set a handover limit (`teams.leader_handover_limit/1`, New team form and context
  settings) that asks for it when a compaction leaves more than that; Codex and Claude only.
- Reading the handover before a refresh (ADR 2026-12-29, `teams.refresh_handover/1`):
  implemented in the daemon and the desktop, pending review. The user reads and edits the
  leader's note before the round closes, and each past round keeps it. Paired devices have the
  commands and a shared fixture; their screens are built outside this repository.
- Agent teams, store (ADR 0114, #455): the daemon keeps teams in the journal
  (`teams`, `team_members`, `team_updates`) and enforces the membership rules with
  their error codes; a member cannot be archived, its own Reviewer setting is refused
  with `team_member` and does not run, and a deleted member leaves its team.
  The `teams/1` protocol (#456) lists, reads, creates, changes and deletes teams for
  local clients; `team.create` starts every member as a named conversation (no turn),
  all or nothing, and `team.changed` / `team.removed` reach every local client.
  Delete team… also deletes the members' conversations by default, stopping the running
  ones first (`teams.delete_conversations/1`, ADR 0114); unticked, they stay. It also lists
  every worktree the team leaves, with size, uncommitted files and unpushed commits
  (`teams.delete_worktrees/1`): those that lose nothing are ticked, those with local work
  are not, and those that cannot go now are locked with the reason. Each ticked one is read
  again before it goes, one that changed stays, and branches are never deleted.
  Tasks (`teams.tasks/1`, #457): `T-n` ids, one owner, the state table of ADR 0114 §6,
  criteria only the leader or the user writes, an append-only history, dependencies,
  and a handover that moves the task's own worktree and branch to the new owner.
  Agent tools (#458): members get the `team_*` tools of the faifocode_agents server, the
  daemon checks the caller's role on every call (`role_forbidden` names the role that
  may), `leader` and `reviewer` are addresses for `agents_send` (`reviewer` names the
  leader while a team without a reviewer has it review, ADR 2026-12-14), `agents_list` shows
  role and lane, and each member's instructions explain its role. The leader's first
  turn carries the goal.
  The goal (ADR 0114 §9): up to 16,000 characters and 24 KiB of UTF-8, so the leader's
  first turn holds it whole. It keeps its line breaks and is refused above either limit,
  never cut. New team writes it in the kit's multi-line field. Typing
  `@` mentions a conversation (`@agent/<number>`), and a number no conversation has stops
  Create. A mention is context only: the leader's first turn lists the mentioned
  conversations with number and title and says it may ask them, and creating the team
  messages nobody. The team page folds the goal after three lines, and a mention there
  opens its conversation. Paired devices get the goal whole (ADR 0116).
  Team activity on the phone (T-8): `team.list` gives each member's `state` and `task` and
  the team's `working` count, and the sealed `team` metadata carries an `activity` count that
  a member's turn start or end changes, so a phone reads the directory again (ADR 0116 §3).
  Automatic turns (#459): only an assignment, a handover, a review and an answered
  decision start a member's turn; every other change waits in Updates for the leader's
  digest, sent when its turn ends or, while it is idle, after the hold of Leader updates
  (ADR 2026-12-30). Pause
  holds every team message in order until Resume, and the team's budget of automatic
  turns pauses it with one decision ("Continue (N more turns)"). The budget (ADR 0114
  open point 2, `teams.settings/1`): a global value the daemon keeps, 40 until changed in
  Settings → Teams, which a team created without its own takes (an older phone included);
  New team and the team's Automatic turns dialog set a team's own, a whole number from 5
  to 200 or no limit, and a larger budget withdraws the budget decision and resumes the team, its used
  turns still counted. The team page shows the turns used of it. The budget counts the turns
  that start: a batch of messages for one member is one turn, and an idle developer with several
  messages in the outbox receives them as a single turn.
  Shared rules (ADR 0114): the owner saves or clears versioned guidance in Team settings.
  Every member reads the current revision when its next turn starts. Existing tasks keep
  their scope and no rule edit starts an automatic turn.
  Context reset (ADR 0114 §11, T-1): a turn the team starts begins a fresh native thread of
  the same provider at a task boundary (developers and reviewers) or past the team's
  threshold (developers and reviewers; `context_reset_turns`, 12 by default), never for a
  user's turn and never for the leader (T-9: exempt under every policy, no context mark;
  its digest is bounded to 40 update lines and 8 KiB, routine updates are one line a
  task, and `team_status updates_before` opens every update behind it, ADR 2026-12-21);
  its first prompt points at the transcript and carries a team briefing of at most 4 KiB.
  ADR 0142: the context a developer or reviewer leaves for another task is parked (four at
  most, open tasks only), and a return to that task resumes its thread
  (`session.context_resumed`) unless the reset rules would have ended it; a fresh context's
  briefing names the task's last review and `git diff <reviewed commit>..HEAD`.
  A reviewer keeps one context per pull request (2026-12-09): no turn, size or cold-cache
  reset, every open task's context parked (32 at most) and resumed on return for the same
  provider. Idle compaction applies to the current reviewer's context while that task is
  unfinished. Routine leader digests are held as Settings → Teams says (ADR 2026-12-30);
  blockers can wake the leader immediately.
  `context_reset` (`task_and_threshold`, `threshold`, `never`) changes through
  `team.update`; the desktop and the phone have no control for it yet.
  Each role has its own context limit (ADR 0114 §11, ADR 0139): `leader_compact_tokens`,
  `context_reset_tokens` (developers) and `reviewer_compact_tokens`, 0 for Native. A new team
  gives its leader 150,000 tokens and the others Native; a team saved before the settings keeps
  150,000 for every role. `team.create` and `team.update` take them.
  While the team is planning the leader is Native (no compaction after its turns, and
  `context_limit_tokens` 0); its limit applies again from the first turn that ends after planning
  (`teams.leader_limit_after_planning/1`). New team shows an alert that says so, and Context…
  says it under the leader's limit.
  Stall watchdog (ADR 0114 §8): 3 minutes after a member's turn ends, a team with work
  left is moved on: an idle developer with a task in progress (or the reviewer with a
  task in review) is nudged once, an idle team wakes the leader with the open tasks at
  most twice, then a `stalled` decision asks the user to wake the leader again or pause.
  A member the user stopped is not woken on its own.
  `team_wait` lets a leader or developer wait 1 to 60 minutes for something outside the
  team and be woken to check; a build runs as a managed background job instead, whose
  wake ends that wait and keeps the watchdog off the member (ADR 0127 §7a). A member's message to a conversation outside the team
  that failed or was never answered wakes that member (message kinds `wait` and
  `message_failed`). A leader's wait ends without a turn when another turn was delivered to
  the leader after it was set (it is not re-armed: the leader calls `team_wait` again if it
  still waits), and moves once when the team did not change; `idle_developer` wakes the
  leader only while a task is left to hand out (ADR 0114 §7, T-12). Waits are in memory
  only; neither has run on a live team yet.
  Disk and done worktrees (ADR 0114 §10, `teams.storage/1`): the team page warns below
  20 GB free and says builds should stop below 12 GB, naming the free space; nothing is
  paused or removed on its own. It lists each done task's worktree still on disk with its
  path and size and removes one only after the user confirms, with `git worktree remove`
  without force and `git worktree prune`; dirty or unpushed worktrees, the main checkout
  and a running conversation's folder are refused in words. Agents have no way to ask.
  Background cleanup (T-23, `teams.cleanup/1`): Remove… and Remove all… close their dialog at
  once; the daemon removes the worktrees one after another on a thread of its own, each
  through the same checks, and the page locks the rows it holds ("Queued", "Removing…"),
  disables Remove all… and shows a summary (removed, freed, kept with reasons) until it is
  dismissed. The state is the daemon's, so it is there when the page is opened again.
  Worktree through review (ADR 0140): a task's worktree stays while its pull request is open
  and under review, and the review points the reviewer's conversation at it. After the merge
  the leader cleans up with `team_task_cleanup`: the daemon closes its own idle provider
  processes in the folder, runs every check, and removes it or says what holds it. Nothing is
  removed without that call or the user's button; a pull request closed without merging, or a
  task the leader closes by hand, keeps the worktree. Each task also has a temporary and a log
  folder beside the repository, and members report other places they used
  (`team_task_places`); the same call removes those on the daemon's computer that are provably
  the task's and unused, simulators included, and lists the rest with a reason. On Windows
  nothing outside worktrees is made or removed.
  Team provider switch (T-2, ADR 0114 "Protocol"): `team.provider.set` moves all or
  chosen members to another installed, signed-in provider with an optional model and
  effort (the new provider's default otherwise). Nothing is interrupted: each member keeps
  a pending switch, shown on the team, that its next turn takes through the provider
  handoff. A Codex or Cursor reviewer (or a leader that reviews for want of one) without
  the team's Full access refuses the change unless the request gives the team Full access
  with the same acknowledgement as Create (T-3); each member then takes it at its next turn.
  A member in a task worktree moves too: its handoff starts where it is, and Cursor and
  Copilot start a fresh context after each later worktree move. The team
  keeps the provider for members added later. The desktop Team page's Change provider…
  (T-3) sends it: a provider select of every provider (one not set up disabled), model
  and effort side by side, every member checked by default, a note on members running a
  turn, and each member's result once sent. On a move to Codex without the team's Full
  access, a checkbox gives the team Full access so the reviewer moves too; left clear,
  the reviewer stays on its provider. The member list shows each
  member's provider and a pending switch. The member's composer names the switch as soon
  as the team records it: an idle member's shows the new agent and model, a working
  member's keeps the current one with "→ <agent> after this turn". Not yet in the phone UI.
  Per-task review (#460): a task entering In review is queued for the team's reviewer,
  first in first out, as an ADR 0067 `review` message with its criteria and the diff of
  its branch against the integration branch; `no findings` makes it Ready, findings go
  back to the owner with round + 1, and past `max_rounds` the task is Blocked.
  Lanes (#461, T-10): a developer's lane is a name the leader renames with
  `team_lane_set` (logged with its reason). Lane paths, shared and allowed paths, the
  outside-lane check and `team_paths_allow` were removed (ADR 0114 §4); a team stored with
  them still loads, and paths an older client sends are ignored.
  Leader interrupt (T-11): `team_member_interrupt` stops a member's running turn with
  `stopped_by: leader` (its waits and background jobs stay), puts the leader's message first
  in the next batch, and is limited to 3 per member per hour (ADR 0114 §11).
  Decisions (#462): the leader raises a question with two to four choices
  (`team_decision_raise`, `team_decision_withdraw`); only the user answers through
  `team.decisions.answer_batch` or the legacy `team.decision.answer`. The desktop shows
  the answers as given before the engine replies. An answer
  unblocks its task and starts only the developer's turn, or the leader's when no work in
  progress waits for it. A choice marked `close_choice` lets the developer close the task
  without a merge; the leader reads both in its digest. The leader's first plan waits as
  "Start these N tasks?", and the
  budget's decision continues or stops the team.
  Merging (#463): a Ready task whose dependencies are done is offered once — to the
  leader's digest under `mergePolicy` `leader`, as a "Merge T-n?" decision under
  `user`, and again when that setting changes — and becomes Done when the integration branch contains its branch
  (`git merge-base --is-ancestor`, checked after every member's turn and on
  `team.get`), also for a merge made by hand.
  Repository ([ADR 0123](decisions/0123-team-and-task-repository.md)): the user (Team page,
  Repository…) or the leader (`team_repository_set` with a reason) moves a team to another
  checked main checkout and integration branch; started tasks keep the repository they began
  in, and `team_task_create` may name a task's own repository.
  Branch names (ADR 0123 §9, T-93): a new task's branch is `<type>/<slug>-t<n>` and its
  worktree `<repository>-<type>-<slug>-t<n>`, from `branch_type`/`branch_slug` or derived
  from the title (Vietnamese diacritics removed), refused when taken, renamed by the leader
  only before the worktree exists; older tasks keep `team/<id>/t-<n>`.
  Done by pull request ([ADR 0118](decisions/0118-team-tasks-done-by-pull-request.md)):
  a task that records a pull request is done once `gh` says it is merged, from any open
  state, checked at load, every 2 minutes and with the merge check (at most 20 pull
  requests a check, once a minute a team, on a worker of its own that stops a batch at the
  first request without an answer); errors move nothing and are said once. A task or plan
  is linked only to the one open pull request of its own branch, repository and base, and a
  merge is offered, or permitted by the user, only after a fresh answer that has the same and
  the accepted commit (points 8, 11 and 12); otherwise the leader is told once why. The ancestor
  check skips tasks with a pull request, needs the branch's own commits and accepts
  `origin/<integration>` after a fetch, and the leader closes a task by hand with `team_task_close`. Not yet run on a
  live team.
  Team language (T30, [contract](decisions/2026-11-18-english-ui-team-content.md)):
  application chrome and new fixed system templates are English. Content follows the
  user's prompt; new teams default to Follow prompt (`auto`), with legacy `en`/`vi`
  preserved as fallback preferences. Stored content is never translated retroactively.
  Sidebar (#464): with a daemon that advertises `teams/1`, each team is a branch of its
  repository's tree before the other conversations, leader, developers, reviewer; a
  member's role is in its hint and accessible description. The branch's name opens the
  team, its chevron folds it, and while a decision waits it shows the needs-input mark and
  a semibold name; its menu adds a member or deletes the team, the
  conversation menu joins or leaves a team with the reason when it cannot, and a drop on
  a folder of the same repository joins as a developer.
  `DaemonClient::teamEventReceived` carries `team.changed` and `team.removed` to the
  desktop's `TeamDirectory`.
  Dialogs (#465): New team opens with a notice that is always shown and stops nothing: teams
  are for enterprise-scale work, they can use a lot of time and tokens, and one conversation
  suits a small or quick task (`TeamEnterpriseNotice`, 2026-12-23). It offers the same review
  settings as Review…, with "Developers fix p2 findings without another pass" on by default
  (`developer_fixes_minor`). Its short fields sit in a grid of four, two or one columns, as many as
  the window and the zoom leave room for (`NewTeamForm`, `TeamFieldGrid`), and its Members table
  has a row for each role with the number, the agent and the context limit. The limits
  (`leader_compact_tokens`, `reviewer_compact_tokens`, `context_reset_tokens` for the developers;
  0 is Native, no limit of the team's own) start at 150,000 for the leader and Native for the
  others. Team actions › Context… changes them later with the developers' turns and rest, and can
  restore the defaults, and the usage card names the limit in effect for the open member; the
  dialog says when the team's `context_reset` rule leaves the developers' limits
  without effect (`never`) or a change of task without a new context (`threshold`). An engine
  that does not advertise `teams.context_limits/1` still creates and edits teams; both places then
  say that limits are unavailable and send none of the new ones.
  New team sends one `team.create` with the name, goal, integration
  branch, who merges, the permissions of the leader and the developers (`execution_policy`:
  Read only, Workspace or Full access; Workspace unless chosen; the reviewer's review
  rounds run under the verify profile of ADR 0067: builds, tests and the browser, no
  change to the work), one to ten developers, zero to three reviewers and each role's agent:
  Claude leads and reviews, another ready provider develops, the leader and the reviewer on a
  middle model (leader `xhigh`, reviewer `high`) and developers one tier below at `medium`
  (ADR 0114, "The agent each role starts on"); without Claude a reviewer is chosen only with
  Full access. Add a developer or reviewer starts on the same agents; Change provider keeps
  the provider's default model.
  A refusal keeps the dialog open with the error at the role it names. Add a developer
  sends `team.member.add` with a required name, an optional lane and the agent, hints at the
  reviewer queue from three developers and is disabled at five. Number of developers
  (T-4) adds up to the room left at once on one agent: a row each names a developer and
  its lane, prefilled with the next free "Developer N" and editable; names and lanes the
  team has are refused before anything is sent, and all of them join in one change or none.
  Member header (#467): a member's Agent Workspace header has no Reviewer choice (the
  team's reviewer reviews its tasks); its role is only in its sidebar row's hint and
  accessible description. Leaving the team brings the Reviewer choice back with its setting.
  Team page (#466): Open team shows the team in the workspace area: what waits for the
  user (decisions with the recommended choice first, answered in place through
  `team.decision.answer`), the tasks with a state filter, the
  members, and the updates from `team.get`, newest first. Paused and queue banners explain
  why turns wait. `team.changed` rebuilds it in place and keeps the scroll position. A
  task opens a 720 px dialog bounded by the available window: state and lane badges, the
  facts two to a line, the description as Markdown cut at about 150 px behind Show all,
  the criteria with how many
  are met, and the full history; the body scrolls while the actions stay in view. A valid
  HTTP(S) pull-request URL from task metadata opens through a keyboard-accessible link;
  missing or invalid metadata stays plain text. Hand over… opens a dialog of its own and sends `team.task.handover` with another developer
  and a required reason; Open the owner opens that conversation. The page never grows
  wider than its viewport: text wraps or elides with the whole value as tooltip, a
  decision's sentence choices become rows, the task table drops lane, owner, PR and
  criteria in that order, and the filter becomes a select when its segments do not fit.
  Without the team it explains teams and offers New team.
  Transcript blocks (#468): a member's transcript draws the team's own messages as cards
  (assignment, digest, review request, verdict, decision) with Open T-n; a digest of many
  changes is one card. Anything it cannot read stays the message's text.

- SSH daemon installer consumer (#666, ADR 0124): Connections separates metadata review
  from explicit install consent; verifies an Ed25519-signed version-matched GitHub
  release manifest and artifact SHA-256; installs the complete user-space runtime over
  the verified SSH route; commits after daemon hello, with rollback, managed upgrades,
  start and idle-only uninstall. Production remains disabled until the release owner
  configures the pinned public key. Startup is a user process, with no automatic
  login service. QA uses an isolated same-UID Linux profile and loopback-only runtime.

- The unreviewed workspaces UI layer consumes kit worktree actions/badges,
  searchable picker rows and Connections controls. Repository/worktree switching
  still waits for the existing revisioned acknowledgment. Linux pairing continues
  through authenticated outbound hosted service; this layer does not add SSH setup.
  There is no Worktrees page (ADR 0111): worktrees are created for a
  conversation, from New conversation or the repository picker's Create
  worktree… card, which moves that conversation to the new worktree, and
  switched from inside the conversation. Set up or test… runs the commands of
  `.faifocode/worktree.yaml` on the worktree's base branch, here or on a Runner,
  after a person approves them once for the repository; the worktree of each new
  team task is then set up by itself on this machine ([guide](worktree-setup.md)).
  Local commands have the account's access, without a sandbox. It has offline
  fixture tests; it has not run on a hosted Runner pool, and it is not offered in
  remote-machine workbenches or on Windows machines.
  Connections follows the mock's signed-in page: a page up to 1000 px wide, one
  card per phone and per Linux machine, kit badge metrics, inset activity
  separators and the kit empty state and avatar. Its phone pairing dialog shows
  the QR code and closes once the phone that scanned it is connected: the daemon
  approves a verified claim by itself, with no code to compare (ADR "Pairing without
  a second approval"). Since #419
  (ADR 0119) the Linux rows come from `LinuxMachineModel` and show the route
  (SSH or hosted service), the Connecting / Connected / Reconnecting / Offline state or an
  actionable error (host key changed, SSH key refused, daemon not installed),
  Details with the verified fingerprint, and Connect / Disconnect. "Connect a
  Linux machine" has an SSH (free) mode (host alias or user@host[:port], a
  first-use host key to accept or reject, no password field) and a FaifoCode
  Hosted service (Pro) mode (one pasted pairing link; it opens on this mode when
  signed in with the entitlement). The SSH route is wired to
  `SshMachineBackend` through `LinuxSshMachines` (docs/ssh-transport.md
  "Connections"): live state, the verified host key, a mismatched key shown as
  such, Connect / Disconnect / Remove, Forget old key after a mismatch of a
  key FaifoCode accepted, and Trust new identity after an ADR 0119 rotation.
  Removing a machine deletes its identity and its accepted key from the
  FaifoCode known_hosts file. The hosted service route is wired to the hosted-service machine backend
  through the hosted-service machine list: live state, the pinned host identity, host
  presence ("Host offline, last seen …"), requests that wait for an absent
  host, and pending outcomes. The hosted service is
  gated on the signed-in session's `entitlements` (see
  `AccountEntitlements.h`) and fails closed while the hosted service names none (D-4).
  SSH needs no account. Machines are keyed by the ADR 0119 machine id, the
  daemon's host key fingerprint (for the hosted service, the one pinned at pairing); the
  Hosted service's machine id is a route attribute, so a host on both routes is one row,
  reached over SSH, with the hosted service as the fallback while SSH cannot reach it
  (the row says why and offers Use SSH). Saved SSH machines and, while
  entitled, the hosted service machines connect at launch, so the sidebar
  lists them before Connections is opened. The app owns one set of these
  backends (`LinuxMachines`) that every window shares: one tunnel and one hosted service
  outbox writer per host. Each machine's sidebar heading shows its
  route and state. On every `machinesChanged`, `MainWindowRemote.cpp` registers
  `LinuxMachinesSection::machineBackend(id)` in the window's `MachineSelection`
  through `syncBackends()`, so an opened Linux machine shows its own workspace.
  In the app one window and one sidebar hold every machine, with a section each
  and no dropdown; the branch button is under the composer
  ([decision](decisions/2026-12-30-one-window-for-every-machine.md)). A machine
  reached over SSH has its own workbench there (`MachineWindows`), with the Agent
  Workspace over that machine's daemon, Add repository on the machine and the Chat
  view (ADR 0144). `faifocode_one_window_end_to_end_tests` drives the window over
  three real engines, and `faifocode_one_window_benchmark` measures it.
  Phase 3's first slice adds Files and the editor over the daemon's owner-only
  `fs.*` operations (`fs/1`). Source Control and Git View use the checkout's
  daemon over the same owner socket (`git/1`). Files up to 16 MiB open in parts
  (`fs.parts/1`), and images, file links and diff links of the machine's
  transcript open from the machine (#637). The Explorer, open files and Git follow
  changes made on the machine without Refresh (`fs.watch/1`). Discard Changes
  (`git.discard/1`), choosing and creating worktrees (`git.worktrees/1`) and
  removing a repository from the machine's list work there too. Teams are the
  machine's daemon's too (list, page, creation, decisions, planning), read-only
  while it is away. Search, Replace All and Quick Open run on the machine through
  its daemon (`search/1`). Atlas lists the machine's bundles and shows an open one
  from a private copy that follows it (`fs.bundles/1`); nothing is installed on the
  machine, and renderers do not run. Terminals run there too (`pty/1`): a shell keeps
  running when the connection is lost or the window closes, and the next window
  offers it. Closing its tab ends it. Shell
  integration is loaded there for bash, zsh and fish. "Type in Terminal" in
  Settings stays off, because its commands set up This Mac.
  The Mac app's machine's workbench has been accepted against a real Linux host over
  SSH with a fake provider and temporary repositories: files and editing, auto
  refresh, Git diff, stage and commit, Discard, images and links, Search and
  Quick Open, new worktree conversations, Teams, Schedules, Pull requests,
  attachments, a command sent from Terminal to a conversation, and recovery from a
  dropped tunnel, a paused or restarted daemon. Not covered: the Mac sleeping, real
  provider turns and control of the Linux machine from an iPhone. A shell started
  with fish 4 reports its directory without a host name, so an attached command
  says where it ran; a fish started inside the shell loads no integration and may
  still say "Directory: not reported". A Linux machine needs a daemon with the
  updated script.

- The unreviewed Pro overlays layer uses kit Quick search and conversation menus.
  Compact conversation window preserves the mounted session/draft and restores
  window geometry. The macOS window has no title bar: the window buttons sit in the
  sidebar's top band, followed by the sidebar toggle (View > Hide Sidebar, ⌃⌘S), as in
  the Qt mock, and the band ends with the Attention bell; the Connections button sits beside
  the account at the bottom. Files and
  changes left the sidebar for the View and Git menus; below a 1600-point window width the
  sidebar is 15% narrower. The repository/worktree picker follows the mock: it lists
  another repository before switching (ADR 0105). Native acceptance and release
  remain deferred.

- Each conversation opens as Chat, Editor or Git, as in the Qt mock: a Git | Editor | Chat
  switch leads the header (View > Git View, Editor View, Chat View). Editor shows the
  explorer, the content tabs and the conversation on the right; Git the worktree's changes,
  the selected change's diff and the conversation; both put the header across the window.
  Each conversation keeps its view for the session, the compact window shows Chat, and Git >
  Source Control opens the Git view. Column widths follow the mock's 1600-point breakpoint on
  the conversation side. The views reuse the explorer and the change list unchanged; their
  move onto kit widgets (#402) is separate.

- Pro header/composer now compose kit buttons, model-search field, usage ring,
  meters and composer/attachment recipes. The header stays 44 px, with number,
  compact title, status, worktree and Reviewer choice, and no user tags (ADR 0117).
  The input retains IME/draft/steering
  behavior and a caret-aligned placeholder. This is implementation work in the
  unreviewed UI stack; automatic reviewer assignment is not provided by this layer.

- Pro sidebar uses kit navigation, the mock's tree (#537) built from the faifo-qt sidebar
  tree parts: a repository is the root, its teams branch directly under it, "Conversations
  (n)" labels the rest where the repository has teams, every conversation is one line
  (the state's mark, title and #number; role, state, origin and worktree in the hint),
  guide lines run under each chevron, and folds of repositories and teams survive a
  restart. Also the mock's
  editable repo/conversation filter, a machine header with its chevron, and update pills.
  The filter matches names/paths or titles in place, keeps matching ancestors, temporarily
  reveals folded/previewed results, and restores the normal tree when cleared. It retains its
  temporary query through local/selected-machine updates without changing selection or order.
  Cmd+Option+K focuses it on macOS (Ctrl+Alt+K elsewhere); Cmd+P remains global Spotlight.
  Escape clears; Enter does not navigate. New filter text follows the UI locale (vi/en).
 Rows draw no user tags and the sidebar has no tag filter (ADR 0117); the
  daemon still stores tags and their catalog (ADR 0107, 0113) for other clients.
  Repository groups keep pin order, then name/path order across conversation and
  team updates; conversations inside each group still follow their newest turn.
  A repository header of this computer drags to another place with everything under it,
  with a drop line and scrolling at the edges; its menu has Move up and Move down. Pinned
  repositories move among the pinned ones and the others among the others. The first move
  of an unpinned one stores the order (`sidebar/repositoryOrder`, desktop only), after
  which a new repository joins the end; filtering turns moving off.
  Storage pressure warnings consume the local daemon's existing size-status contract,
  and "Waiting for you" comes from the daemon (ADR 0112). It matches
  `workspace` and `workspace/storage-warning` at zoom 1 and 1.25 (#158).
- Attention ([2026-12-22](decisions/2026-12-22-desktop-attention.md)): one page of the
  conversations that wait for the user, in Needs reply, Needs review and Unread results, from the
  sidebar's Attention bell, a repository's menu or View > Attention. Questions and team decisions
  are cards with their own words; a picked reply is shown and sent by Send reply, or the question
  is marked as done. Pull requests and unread results are compact rows per conversation, with Mark
  as read and Mark all as read. Failed jobs and failed turns are not listed. It filters by group, repository and
  machine and keeps the last verified entries of an offline machine. It covers This Mac, machines
  with a window and the machine picked in a sidebar (read only); pull requests and teams are This
  Mac's only. Phones do not show the question yet (`session.open_question/1` is ready for them).

- Lite shell implementation now connects the Qt mock activity rail to Explorer,
  Search, Source Control and Settings. First use opens a folder welcome surface;
  the open file's path leads the status bar, so only the tab strip sits above the
  text. The Explorer, activity bar, tab strip, status bar View diff, terminal placement and
  the single status bar follow the Lite mock (#149); `FAIFOCODE_CAPTURE_STEPS` drives
  offscreen review captures (`docs/design-system.md`). Settings opens as a page of
  the window, shared with Pro through `core/src/app/SettingsWorkspace` (#155).

- Explorer and Source Control rows (T-19): a file leaves the folder's chevron slot free, so its
  icon and its name start where a folder's do at every depth; in Source Control a file's icon
  sits under its group's title. Both columns open at one width (288 logical px, at the
  interface zoom) in Lite and Pro, and the width the user drags either of them to is the one
  both open at for the rest of the session; it is not saved across launches. The row columns
  come from the kit's recipes (`core/src/workspace/TreeRowColumns.h`).

- Két UI stack: Lite and Pro use Porto Faifo Sans as the primary interface face, with
  Inter/platform fallback; fresh editor settings use Porto Faifo Mono at
  14 px, and a saved KÉT Sans Mono choice moves to it. Interface zoom (90–125%) is a setting
  apart from the interface font size (13–16 px) and is published to the
  kit's Appearance (ADR 0104), terminal initial colours resolve tokens, and Mermaid theme
  resources resolve token placeholders at rendering time. Overall UI acceptance
  and rollout remain deferred; see `tasks/ui-implementation-stack.md`.

- The activity-index backfill runs after open in bounded passes (ADR 0097), so
  the first open after upgrade no longer indexes the whole history. A session's
  activity appears ungrouped until it is indexed; sessions with new events go first.
  Groups indexed before `activity_files` existed list their changed files the
  same way after the index drains (ADR 0102).

- Legacy turn-number, title and turn-start backfills run only for journals below
  format 1 (ADR 0096), so opening a stamped journal no longer rescans history.

- The journal records its format in `PRAGMA user_version` (ADR 0095). A daemon
  refuses, without writing, a journal newer than it supports; startup compaction
  leaves it untouched. Earlier releases do not read the marker.

- Session fork copies one read snapshot in bounded event-loop passes into an
  unlisted identity and stores the fork in one final transaction (ADR 0094).
  Failed, abandoned and interrupted copies become history purge work.

- Session deletion commits the tombstone, cleanup work and per-generation state
  without deleting bulky history (ADR 0093). That history is unreachable and
  drained in short event-loop passes; the tombstone outlives the purge marker.

- Daemon Atlas readiness requires a complete line for the owned viewer port and
  ignores partial/embedded/truncated-prefix or post-stop output (ADR 0083). Start
  results are delivered once even if the process exits immediately after ready.
  Synthetic CLI cases and the full Pro suite pass; executable/port trust and
  wider tunnel/renderer lifetime acceptance remain separate.

- Atlas process readiness requires a complete banner for the current attempt's
  selected loopback port, including truncation/restart and stop-time guards
  (ADR 0081). Executable/listener identity and broader lifecycle remain open.

- The local Qt client applies transport backpressure before hello (ADR 0079),
  limiting unread socket bytes to one maximum frame plus header while preserving
  valid pipelined events. Broader IPC work/queue/lifetime bounds remain open.

- Local daemon/client credential reads share a 4-KiB raw-file bound (ADR 0078).
  Unix admission checks the opened descriptor's ownership/type/permissions;
  unsupported files remain intact and client reconnect can recover after repair.

- Accepted local IPC sockets bound Qt's unread receive buffer to one maximum
  frame plus header (ADR 0077). Pipelined exact-limit requests resume without
  loss after dispatch pauses, both before and after authentication.

- Local turn acceptance commits state/configuration and its two/three events
  together before publication (ADR 0076). Failed queued/configuration/projection/
  commit writes leave no accepted prompt; repair/retry and independent-reader
  visibility are covered. Whole-command idempotency/crash recovery remains open.

- Reference-based previews use bounded validated ownership and verify blob
  SHA-256 before decoding the same byte snapshot (ADR 0069). Unknown metadata,
  linked roots and mismatched bytes remain intact and return unavailable.

- Fork prepares validated media ownership before committing copied history
  (ADR 0068). Failed preparation rolls back the journal; conflicting destination
  metadata is preserved. Matching prepared ownership permits retry after a
  database commit failure; reopen cleanup preserves source-owned images.

- Image publication requires a checked atomic ownership-file update (ADR 0067).
  Invalid metadata is preserved, repeated hashes are deduplicated and failed
  writes cannot publish successful new references. Fork-copy and orphan bounds
  remain separate work.

- Long-lived provider stderr draining has a Codex/Claude/Cursor process regression:
  two 32-MiB floods retain only the newest 1 MiB while stdout round trips and
  subsequent calls continue on the same process. The fixture uses no real CLI.

- ACP v1 capability negotiation requires explicit boolean support (ADR 0090).
  Missing/mistyped loadSession and image flags no longer retain baseline support;
  Cursor does not issue session/load when it was not advertised.

- Malformed normal-sized provider frames reject their process generation (ADR 0089).
  Syntax/UTF-8/non-object frames and raw control bytes cannot be followed by a
  dispatched suffix. Pending calls receive a static error and a fresh process can
  recover; method schemas and absent-response deadlines remain separate.

- Matched provider responses require one valid result/error envelope (ADR 0075).
  Malformed replies fail their callback once, without successful initialization,
  unrelated-call failure or echoing malformed payloads. Null void results and
  Claude message-only errors stay compatible; method schemas remain separate.

- Provider responses preserve numeric call identity (ADR 0074): strings, booleans
  and fractional ids cannot consume pending calls in Codex, Claude or Cursor,
  including Codex oversized responses. Valid replies still complete exactly once.

- Cursor model-catalog subprocesses drain both channels while running and enforce
  a shared 1-MiB output budget (ADR 0088). Excess output and unsuccessful exits use
  the existing fallback catalog; successful exact-budget output remains usable.

- Provider version probes bound merged output while reading and require successful
  exit before accepting a banner (ADR 0072). Concurrent executable generations
  retain their own result; failed probes remain retryable without a cached version.

- Claude/Cursor stdout enforces the 16-MiB limit per raw line before parsing,
  including complete lines and partial suffixes after valid lines (ADR 0071).
  Bounded reads and failure draining preserve valid frames and fresh generations.

- Oversized provider routing uses bounded JSON string decoding and structural
  path segments (ADR 0073). Invalid captured metadata withholds all routing fields
  for the line; valid escapes/Unicode and subsequent messages remain usable.

- Oversized Codex line scanning retains at most 64 routing frames, tracking deeper
  containers with a scalar depth (ADR 0070). Shallow fields after the nested value
  still route correctly; broader provider framing remains under audit.
- Existing media blobs are validated before dedup returns a reference (ADR 0066):
  exact bounded bytes, regular nonsymlink files and owner-only permissions.
  Invalid entries remain intact for repair; reference durability remains open.

- SessionHost preserves failed stream prefixes and orders later provider events
  behind a bounded retry queue (ADR 0062). Count/byte caps, unsupported oversized
  payloads, rejected command acceptance and session deletion are covered. The
  queue is volatile; crash durability and whole-command atomicity remain open.

- Append verifies complete superseded-delta removal and running-activity
  settlement before committing (ADR 0063). Partial ignored writes roll back;
  partial indexes restrict settlement checks to running rows in the target turn.
  Large running turns and initial index construction remain separate bounds work.

- Failed activity-backfill commits preserve their diagnostic and release the
  write transaction (ADR 0064). Any failed constructor stage also closes the
  journal connection (ADR 0086): subsequent operations cannot revive or mutate
  that object. A separate connection can repair and a fresh object reopen while
  the failed object remains alive; broader startup recovery remains open.

- Media cleanup requires a complete bounded reference catalog before deleting
  metadata or image bytes (ADR 0065). Unknown shapes, symlinks and read failures
  preserve shared data; valid/empty catalogs retain existing cleanup behavior.
  Reference write/copy durability and broader media bounds remain under audit.

- Fork preserves unsupported source cursor/turn values rather than coercing them
  into copied metadata (ADR 0061). Integer-only projection and nonnegative checks
  reject the copy before destination writes; repair/retry/reopen are covered.

- Fork checks complete per-table copy counts and its required timestamp in the
  transaction (ADR 0060). It also refuses a destination claimed during the provider
  round-trip, preserving existing/self/deleted targets and allowing empty history.
  Whole-history fork work bounds and broader source validation remain separate.

- Journal append requires each mandatory delivery/replay/activity/blob row and
  session cursor to be stored before reporting success (ADR 0058). Ignored writes
  roll back partial changes; commit diagnostics survive rollback. Multirow
  projection cleanup remains separate hardening work.

- Append validates integer/nonnegative cursor and turn counters before arithmetic
  and reserves the whole cursor range for a large-item transfer (ADR 0059).
  Unsupported/exhausted values remain intact for recovery; final valid slots work.

- Provider cleanup also validates the ownership JSON shape before deciding a
  thread is unreferenced (ADR 0057). Malformed/newer metadata keeps local deletion
  and queued cleanup pending without rewriting the unsupported value.

- Provider cleanup requires a complete successful ownership-catalog read before
  deleting a provider thread or accepting a new local deletion (ADR 0056).
  Query and mid-fetch failures keep queued work pending and local history intact;
  retries after repair still protect shared threads.

- Current staged-attachment cancellation now bounds candidates and mutation bytes
  (ADR 0054). Logical cancellation retires the identity until all revisions drain
  through existing maintenance. Unknown/oversized manifests remain unchanged for
  recovery; ignored writes, busy writers and commit failures cannot report success.

- Session deletion rolls back and releases its transaction on commit failure;
  ignored tombstone/work writes and incomplete history deletion fail without
  committing partial state (ADR 0055). Retry preserves generation/operation fences.
  Whole-session deletion work bounds remain a separate hardening item.

- Cloud envelope ACK cleanup uses bounded transactional metadata maintenance;
  invalidation instead removes one exact cache identity before retry (ADR 0053).
  Receipts commit with a scoped recovery cursor before credential mirroring/raw
  ACK, preserving retry after storage failure or restart. Regenerated cache cannot
  inherit an old cursor or receipt; stale account upload callbacks cannot restore progress. Oversized cache
  invalidation fails closed; legacy unmarked cache and decoding need separate recovery.

- Provider/cloud deletion completion updates only the identified durable work row;
  completed jobs are reclaimed by bounded metadata maintenance (ADR 0052).
  Indexed pending pages preserve round-robin order without scanning completed
  backlog. Ignored updates and malformed provider-target JSON cannot report
  completion. Per-record JSON limits and explicit deletion remain separate audits.

- Staged attachment expiry now uses bounded transactional manifest/chunk passes
  and durable cursors (ADR 0051). An expiring identity stays reserved until every
  old chunk is gone, preventing reuse from adopting stale bytes. Invalid begin
  requests no longer trigger cleanup; idle maintenance continues unfinished work.

- Command/audit/tombstone/orphan metadata cleanup now runs transactional row/byte
  bounded passes with durable cursors (ADR 0050). Command/audit caps use accepted
  write order to preserve newly stored results after wall-clock rollback; idle
  maintenance resumes unfinished work. Physical caps are eventual, and unsupported
  oversized rows remain retained for the separate recovery workstream.

- ACK acceptance now commits the client cursor and a durable raw-cleanup queue;
  physical delivery-event deletion runs in bounded, transactional passes at ACK,
  reopen and idle maintenance (ADR 0049). Slowest-client/generation fences remain
  intact. Cleanup preserves a contiguous raw tail: an oversized/unsupported row
  defers the rest of that generation, and SQLite builds without the required
  byte-length capability retain queued data for later handling.

- Global large-payload orphan GC now runs bounded transactional passes with durable
  cursors, generation-wide pending-raw protection and exact replay-transfer lookups
  (ADR 0048). Idle maintenance continues chunk cleanup across passes. Unsupported
  oversized legacy blobs/chunks remain retained; other retention sweeps and complete
  media/archive enforcement remain in the backend hardening plan.

- Bounded large-tool manifests now use existing detail transformers when the
  hydrated JSON plus manifest fits the shared 1 MiB pass budget. Digest/identity
  validation and transactional replay/blob cleanup preserve corrupt, shared,
  unacknowledged and unsupported payloads (ADR 0047). Images, legacy monolithic
  blobs and larger payloads remain outside this lane.

- Generated images that older Codex builds journaled inline lose only their unused
  base64 pixels once eligible, one large payload of at most 16 MiB per idle pass,
  keeping prompt and saved path (ADR 0098). Inline images in older MCP and dynamic
  tool results become placeholders that keep their slot (ADR 0099). Previews of
  compacted images remain #128 work.

- The daemon records when a conversation is archived (`session.set_archived`,
  `archived_at`). It deletes conversations archived for more than 30 days, one
  per idle pass, through `session.delete` (ADR 0100). Desktop sends archive,
  restore and worktree archive to the daemon and pushes earlier local archive
  state once; the Storage setting is still to come.

- The owner-only size-policy backend supports revisioned 1/2/5/10 GB SQLite-page
  targets and warning status (ADR 0046). Recent-detail pressure is opt-in via an
  explicit policy save. Desktop now exposes a separate Save database target action,
  allowed targets and warning percentage, compatible with older detail-only daemons. It reclaims
  free pages first and completes bounded expired sweeps before recent detail,
  preserving Forever/off and all existing turn/ACK guards. It is not a hard
  filesystem quota or complete #128 media/archive/storage enforcement.

- Completed MCP/dynamic tool arguments above 5 KiB can retain a 4 KiB display-only
  excerpt with a visible trim label (ADR 0043), including a one-time upgrade of
  text-only compaction markers. Successful plain structured results now support
  sanitized display-only excerpts sharing the result text budget (ADR 0044).
  Resource-bearing shapes, payloads above the bounded lane and media retention remain separate work; existing turn/ACK/idle guards are unchanged.

- Journal replay-detail retention now also stores explicit file-diff excerpts with
  original line statistics (ADR 0040), following command output (ADR 0038) and tool
  text/reasoning (ADR 0039). The existing age/acknowledgment/latest-turn guards and
  per-pass byte budget apply. Configurable budgets, blob/media policies and Storage
  settings remain tracked in #128; these changes do not imply a deployed daemon.
  Adjacent redundant tool starts can also be removed without changing transcript
  order or dropping start-only fields; interleaved and incomplete cases remain
  protected (ADR 0041). Local detail-retention preferences now persist with revision
  checks and explicit IPC capabilities (ADR 0042); archive/media policy and
  the complete Storage page remain pending. The native Storage page now exposes the
  supported detail period and automatic-detail switch, revision-aware immediate saves,
  reload-on-conflict/error and advisory SQLite page usage; image/archive
  controls remain pending. Storage also shows advisory SQLite/WAL/SHM
  file lengths and filesystem availability, with a below-5-GB notice on refresh
  (ADR 0045); these are not total application storage or background monitoring.

- Desktop discovers conversations created by a phone or another daemon client while
  it remains connected, without switching the selected conversation or reloading
  existing transcripts. Catalog/event races recover through journal cursors.

- Conversation numbers and agent-to-agent messaging (0.1.49, ADR 0027): every
  daemon conversation has a host-unique `#4821` number, backfilled for existing
  journals and shown at the start of sidebar rows and the conversation header.
  Claude, Codex and Cursor turns receive their own `faifocode_agents` MCP server
  (the daemon executable's `--mcp-agents` mode, a per-conversation token and an
  agents-only IPC scope). Messages to idle conversations start a turn; busy ones
  receive them, together and in order, when the turn ends (`urgent` puts a message first; on a team only the leader may send it, and it steers the member's running turn, `steering` or `urgent_waiting`; `team_member_interrupt` is the leader's last resort, ADR 2026-11-26); a final answer
  returns as the reply. Hop, chain and hourly limits hold runaway exchanges for
  the user's next turn, and requests expire after 24 hours. Delivered messages
  show as labelled agent bubbles, the sender and receiver get "Sent to @agent/N" and
  "Sent as the reply" notes, a woken conversation's sidebar row names its sender
  while the turn runs, and `#` in the composer completes numbers that the daemon
  resolves into references for the agent. Verified with fake providers, a
  metadata-only Codex probe and an authorized live run (Claude Sonnet and Codex
  `gpt-5.6-luna`): both directions of `agents_send`, the automatic reply,
  re-injection after a daemon restart and a fork's own number. Cursor live
  turns and Codex per-thread config on `thread/fork` alone are not verified.

- Automatic turn review (ADR 0067, #120). A conversation can name a
  Claude reviewer conversation, an existing one or a new read-only one, through
  local `session.reviewer.get/set`. Each completed turn with changes sends the
  reviewer one `review` request with the diff between two worktree snapshots
  (tracked and untracked files). The review turn runs in Claude plan mode with
  every permission request denied. Codex is not a reviewer yet, because its
  process-wide browser MCP server approves itself. A reply with findings starts
  the working agent's fix turn until `max_rounds` (default 2); "no findings",
  auto-fix off or the last round only records the reply. Verified with the
  scripted fake providers and sidecar tests. Desktop no longer offers a reviewer
  choice for a single conversation: agent teams review instead (ADR 0114), and the
  chat header's Reviewer button is gone. The transcript shows review requests,
  skipped reviews and recorded reviews attributed to the reviewer. Verified
  offscreen and against a real daemon with the fake provider. No live provider
  run or native capture was made.

- Claude usage separates SDK session estimates/tokens and query budget from optional
  Admin-key organization month-to-date cost/tokens. Admin credentials remain in a
  separate host Keychain entry, outside agent environments and journals. Reports are
  available read-only to paired iPhones through a context-fenced configuration read;
  they do not pretend to expose prepaid balance or account spending limits.

- Transcript links open text/source files in Agent detail editors; images, PDFs,
  audio and video use the platform default app, inside or outside the worktree;
  folders, application bundles, executables and other types are revealed in the file
  manager, never launched. Web and mail links open; other schemes ask with the full
  URL, and network file locations (UNC, `file://host`) are refused.
  Completed assistant Markdown links and file activity actions carry their
  journal event identity in live and restored transcripts. An absolute path opens
  that file directly; FaifoEngine resolves a relative one against the recorded
  checkout, so switching execution does not retarget a same-named file. The Read title and Open resource use that same file route.
  Activity file actions do not fall back to a raw path without a source event.
  MIME and bounded content checks keep binary data out of transcript-opened editors.

- Claude from a user's install: without a Claude Code in the package, FaifoEngine looks for
  the tested SDK and Claude Code pair under `~/.faifocode/claude/`, reports its state and the
  commands in `provider.runtime_status`, and runs a turn only when the files match. It never
  installs or changes them.
- Packages without Claude: they carry the sidecar's own files only, and every packaging step
  stops on a tree that holds the SDK or CLI. `FAIFOCODE_BUNDLE_CLAUDE=ON` bundles them into a
  development build.

- Claude BYOK on macOS: Settings → Providers saves a host-scoped key in Keychain,
  checks Anthropic catalog access, selects inherited/API authentication, and sets
  an optional estimated query budget. Local-only IPC never journals keys; paired
  phones use the host configuration. Active queries retain their credentials;
  background-task rotation is fenced. See ADR 0026 for verification and release limits.

- Viewed/generated local images are retained as session-scoped daemon media before
  journaling. Desktop and existing iOS media readers use those references after
  browser capture cleanup; missing/oversized sources retain an explicit unavailable
  result. Existing path-only history still requires its original file.

- Claude conversations advertise worktree switching to Desktop and iPhone between
  turns, after background tasks finish. The same provider thread and conversation
  resume in the selected cwd; returning to a previous cwd copies the newest persisted
  Claude transcript instead of reusing an older project-folder copy. Cursor and Copilot
  switch between turns by starting a fresh context in the new worktree, pointed at the
  transcript. Installed-device acceptance requires the updated daemon.

- Private desktop chrome and Agent Workspace UI use embedded Porto Faifo Sans 1.3.0
  TTF faces (Light/Regular/Medium/SemiBold/Bold), with the existing platform fallback
  stack; Porto Faifo Mono 1.3.0 (Regular/Medium/Bold) is embedded and registered beside it
  for code and the terminal. Both are SIL OFL 1.1. Core's
  `faifocode_cm_add_bundled_fonts()` (`core/cmake/BundledFonts.cmake`) pins the official
  release archives by SHA-256; font files stay in compiled resources and their
  licence ships with application notices.

- `/compact` works through FaifoEngine (ADR 2026-12-21): Codex and Claude, and Copilot and
  Antigravity while their ACP session offers the command. Cursor and control v2 clients do not
  have it. Verified with fake providers only.
- A conversation outside a team hands over to a new context (ADR 2026-12-30): `/handover`, or a
  Settings limit that is off by default. Verified with fake providers only.
- The browser tools target elements by role and name or grid cell, keep a login between sessions,
  fill secrets the agent does not see, and capture full pages or elements with masks and marks
  (ADR 2026-12-30).
- Browser semantic trees can serve as a bounded baseline for changes. Replies carry a
  replayable delta, confirm an unchanged scope, or provide a fresh bounded tree. Inspect
  resolves a current semantic key to an action ref within the same snapshot. Inspect also
  finds, relates and extracts within that view, and Wait checks element, state, count and
  change conditions that pass only on complete evidence.
- Browser design parity v1 is opt-in through JSON-RPC and MCP. It compares exact
  observation and capture pairs and pages measurement groups within a byte budget.
  Scoped reports make structured claims, with viewport pixels available as context.
  See the [design parity protocol](../apps/browser/README.md#design-parity-report-protocol).
- Desktop compaction status reconciles daemon live events with retained transcript windows.
  Returning after an inactive completion clears the compacting overlay; restoring an
  ongoing compaction preserves it. Canonical item identity prevents duplicate rows, and
  duplicate terminal events cannot reopen a completed compaction. Fake-daemon regressions
  include provider activity arriving during the refresh and overlapping compactions.

- Peer transport host phase 3 (0.1.37): libdatachannel with signed SDP,
  active-pairing verification, expiring grants, revocation, connection epochs,
  three bounded ordered channels, cursor subscriptions and encrypted command
  results. peer transport and mailbox dispatch share the journal's command deduplication
  and the cloud-safe encrypted event projection. Native clients remain phase 4;
  removal of legacy event upload remains gated for the later migration. The current
  mobile app keeps its Control v2 path. The daemon lists `events.forward_only/1` in each
  heartbeat and follows the answer: while the answer lists it, events reach clients as frames
  and content-free notices instead of uploads, and withdrawing it resumes uploads after the
  journal head. An upload the relay refuses with `events_forward_only` (it stores no events)
  turns forwarding on at once, and answers without the capability are ignored for five
  minutes after such a refusal. A 429 `append_rate_limited` waits and retries like an
  unavailable relay. See `remote-clients.md` for what the daemon does.

- Async assistant questions expire with their originating turn (completion, provider stop,
  or a new turn). Canonical expiry receipts hide live and replayed unanswered question
  cards without leaving empty transcript rows; answered cards remain visible. Late items cannot
  reopen an old question, and an answer queued across completion cannot start another turn.
  Blocking provider questions keep their existing arbitration. Focused fake-provider tests.

- Negotiated daemon activity summaries (0.1.30, ADR 0022): ordinary local Desktop
  transcript reads and live events omit grouped command/tool details. Opening a
  group loads bounded, cursor-fenced detail pages; output/status changes catch up
  while open, collapse fences late replies, and explicit conversation copy still
  reads full canonical history. Capture/compare and screenshot observations stay
  outside groups. Legacy clients and the current hosted service/mobile projection are unchanged.

- Explicit economic context harness (ADR 0021): persisted `compactWindow` on new
  and resumed daemon turns, idle configuration changes and forks. Codex receives
  native compact config; Claude receives `extraArgs.autocompact`. Model capacity
  is preserved, defaults stay provider-owned, and background tasks prevent policy
  changes that would close their query. Claude usage retains its resolved
  `autoCompactThreshold` when available. Deterministic fake-provider/SDK coverage;
  native threshold resolution and cost savings are not verified. Codex 0.160.0
  accepted the config in a metadata-only start/resume probe with no model turn.
  The native model picker exposes Auto/272k/500k/1M/Custom, preserves drafts
  until Apply, supports Cancel and revision-fenced Retry, and blocks compact
  changes during active/background work or disconnection. Physical model capacity
  remains a separate reported value; unknown capacity is not guessed.

- Desktop consumes CM `cm-v0.3.6`. Reopening an existing file refreshes clean
  buffers from disk while retaining unsaved edits. Mermaid uses the canonical KétSuite light/dark
  theme snapshots shared with iOS: Inter 13px, compact geometry, semantic outcome
  classes, rounded connectors and 12px rectangle corners while retaining pills.
  Qt SVG keeps explicit `classDef`/`style` colours, readable state labels and early
  sequence styles. The v7 renderer cache regenerates diagrams from older themes.
  GitService cancels pending Git processes before teardown so callbacks cannot
  access destroyed snapshot/worktree data when windows close.

- Codex forks request `excludeTurns`: forked history comes from the local journal,
  avoiding oversized provider responses that terminate the shared app-server.
- A Codex message over 16 MiB no longer kills the shared app-server and every
  conversation on it: the daemon skips that line, shows a notice in its thread,
  and still ends the turn when the skipped message was `turn/completed`.

- Claude sidecar completes a settled turn at the SDK result boundary instead of
  waiting for lingering output after closing prompt input. Accepted unanswered
  steering still keeps the turn open. A fake-SDK regression covers output that
  never ends after its result.
- Provider host instructions carry the restored 0.1.10 response guidance
  from `runtime/ResponseGuidance.h`. Claude (system-prompt append) and Codex
  (`developerInstructions`) receive it once per session instead of in each user
  message, where every turn added another ~1.2k-token copy to the history. The rules for
  agent-started turns, the execution context and team planning are there too; each turn
  carries only one line of facts for them (ADR 2026-12-21). Cursor's
  ACP has no system prompt, so it still arrives with each turn in the host block.
  The guidance asks for Vietnamese self-address "tui", light playful
  tone, accurate 🟢/🟡/🔴 progress and concrete next actions. The longer flirt-comedy
  prompt is removed. With the faifocode_agents tools (ADR 0106), each user-started
  turn records its work with the `work_report` tool instead of a markdown matrix.
  A team's developer or reviewer does neither, because the team board records its tasks:
  - the daemon merges items by key into the conversation's ledger, so unfinished work
    carries forward and implementation, verification and delivery stay separate checks;
  - report calls persist pending ledger data; only the actual terminal event closes
    the turn with its latest scoped report card. Ongoing work keeps the run line;
  - Copy conversation exports the report as a table.

  Without the tools, or when the call fails, the turn still ends with the localized
  task/status/evidence/next-action matrix. The header's Work report button and the
  card's footer open one Report tab in the right pane. It shows the selected
  conversation's last terminal report (`session.work_report.read`), with Open and All filters,
  scoped to the current request. Reads/reopens and scope refreshes never expose pending
  ledger edits; failed or stopped terminal cards retain that status even if all items are done.
  Steered questions or added tasks resume the prior
  unfinished objective afterward unless the user cancels, pauses or replaces it.
  Resumed turns use the host-provided execution context without a mandatory
  repository, worktree or branch verification and announcement loop.
  After opening, reviewing or merging a pull request, agents remove that pull
  request's linked worktree when it is clean, pushed and unused, and never the
  repository's main checkout; after a merge they also delete the local branch
  with `git branch -d`. Removal is the turn's last command, run with
  `git -C <main checkout>`, because commands fail once their working directory
  is gone; the conversation then continues from the main checkout (ADR 0018).
  The suffix stays outside user-message and steer transcript
  text. Tests verify provider delivery; model style compliance is not guaranteed.

- The shared agent MCP server exposes daemon-owned background start/list/get/stop/
  output for Claude, Codex and ACP providers (ADR 0127). Claude's pinned SDK native
  background/subagent paths are disabled with host settings, tool exclusions and
  deny hooks; the legacy collector/stop/output path remains for drain. Offline MCP,
  sidecar and real-SDK control checks are implementation evidence, not live-model
  or shared desktop UI acceptance. Registry completion uses the durable owner-wake
  path instead of a retained Claude query or a watchdog. The same path carries one owner
  notice when a job stays queued past half its timeout
  (at most two minutes), naming why (ADR 0127 §7a). The daemon owns native cleanup (§4a):
  it retries for a bounded window, then always ends the job and keeps any unconfirmed
  cleanup in internal diagnostics; there is no cleanup warning, dialog, acknowledgement
  command or `needs_attention` state, and daemon 0.1.59 ends such records from earlier
  daemons when it starts. Start/stop require an
  immutable per-turn mutation capability; review origins receive no grant and
  accepted jobs retain their effective-policy snapshot. Claude waits for actual
  SDK process exit; Codex/ACP use dedicated per-conversation processes before
  restoring history and acknowledging a fresh MCP epoch. Offline fixtures pass;
  installed Codex 0.162.1 also passes production-adapter injection controls and a
  separately authorized single cheap-model turn: completed synthetic history
  survives same-ID resume and owned-process/MCP-epoch replacement without recall.
  Pinned Copilot 1.0.112 passes standalone
  offline MCP discovery through process-launch configuration; its adapter uses
  a private immutable file for that bootstrap. A separately approved single Auto
  turn also passes actual CopilotAdapter completed-history/same-ID/MCP replacement
  and process-closure checks; managed mutation is enabled subject to each turn's
  transport ACK and daemon policy. Cursor's `2026.11.11-043ef28` production-adapter
  Composer non-fast probes now verify completed synthetic history, same-ID replay,
  owned-context exit and inventory on the exact fresh injected worker after load.
  The separate gate delta enables Cursor mutation capability; each turn still
  requires successful history restoration and an exact transport-epoch ACK.
  Reviews and stale/pending origins retain no mutation authority, while registry
  reads keep their separate grants. This remains unmerged implementation and
  validation evidence, not release or shared desktop acceptance. See the
  [provider evidence and gaps](decisions/0127-provider-origin-refresh-evidence.md).

- Async assistant-question answers use the conversation's current execution-context
  revision for both steering and follow-up turns; switched conversations no longer
  reject these internal submissions as stale. Delivery errors include the daemon's
  error code and message.

- The daemon carries the agent's browser tab channel (`browser_tab.view/1`) between a browser
  worker and the owner's app: its own per-conversation token, live state and pictures that are never
  journaled. Each **Show Browser** click opens or raises one tab for the page the agent used last.
  New pages can reuse a finished tab and never add tabs on their own. The tab shows where the agent
  acts. The user can watch;
  using the page is not built. This is step 1 of the browser tab: see the decision record for its
  measurements and for what is still planned.
- Standalone browser worker under `apps/browser`, bundled as an external runtime
  on macOS Release builds. Its JSON-RPC/MCP API accepts caller-supplied URLs and
  compares semantic, accessibility, geometry, style, and raster snapshots.
- Settings → Browser can open new agent browsers in an isolated local Chrome window.
  The option is off by default. If the machine cannot open a window, the worker
  falls back to headless and Settings shows its reason. The transcript offers
  **Show Chrome** for a live window alongside the existing **Show Browser** action.
  Only **Show Chrome** asks the worker to raise its page. The native pointer is
  carried in the live picture so the in-app preview shows it once. See [the browser
  tab decision](decisions/2026-12-28-agent-browser-tab.md#10-optional-local-chrome-window).
- Browser tools for Codex, Claude and Cursor (ADRs 0008, 0009, 0011): on by
  default, public websites and loopback allowed (never the local network or
  metadata addresses, checked on the resolved IP), isolated temporary profile. Every provider
  uses the first runtime that resolves (bundled, then source checkout), and
  starts without browser tools when none resolves. Settings changes restart
  idle Codex processes and apply to Claude/Cursor on their next turn. The
  built-in skill also resolves in packaged apps outside a source checkout.
  Screenshots stay visible outside collapsed receipts/groups; browser rows omit protocol
  JSON while keeping concise errors and local export. MCP captures expose their
  original local PNG paths for agent asset/evidence reuse; copies must be made
  before browser-session cleanup (ADR 0023).
  Host instructions automatically route browser work through FaifoCode on new and
  resumed sessions; disabled/unavailable tools produce explicit no-fallback guidance.
  Codex screenshots render in the transcript gallery; Claude/Cursor gallery
  parity remains separate from MCP tool availability.
- macOS computer use (ADR 0030): `apps/computer` builds the separately signed
  `FaifoComputer.app`, nested in `Contents/Helpers`. It owns the TCC grants
  and serves the `faifocode_computer` MCP front. It enforces per-conversation app
  approval, tiers, capture of granted apps only, a single control lease, the
  Stop button and Esc kill switch, and an audit log. Input is background-first
  (ADR 0031): accessibility `observe`/`act`, coordinate clicks mapped to
  accessibility actions, keyboard events sent to one process and an overlay
  pointer; the real pointer is opt-in. Granted apps move to a work display,
  secondary by default, which screenshots show (ADR 0032). `modules/computer` gives Claude and Cursor the
  front with an HMAC conversation token when Settings → Computer use is on (off
  by default), and marks remote-started turns so the agent refuses them.
- Pro desktop shell under `apps/desktop`.
- Desktop repository metadata cached in SQLite for sidebar names,
  with background Git validation and QSettings recent-path ordering.
- Conversation-owned Git worktrees persisted in a separate desktop SQLite map
  at conversation create and turn completion, used by conversation-delete
  cleanup.
- AI Workspace and Codex app-server transport under `modules/ai`.
- FaifoCode Daemon core under `apps/daemon`, with authenticated framed IPC, Codex,
  Claude, and Cursor process ownership, approval brokering, SQLite cursor replay, outbound Control
  API v2 synchronization, encrypted command/event envelopes, and provider-neutral
  transcript paging by turn. The daemon remains the full-history authority while
  the cloud keeps only an encrypted 24-hour hot replica.
- Desktop daemon client under `modules/remote`; the Agent Workspace starts or
  attaches daemon sessions. A negotiated local transcript window loads only the
  selected conversation's newest turn first, then the preceding two turns with
  event/byte limits and lossless within-turn backward paging. Reopening a warm
  conversation reuses its retained window when nothing changed; otherwise it
  replaces it with the newest three turns in one read.
  Cold inactive conversations are metadata-only;
  older daemons retain compatibility compact replay.
- Independent Linux headless daemon build and versioned runtime packaging, with the agent browser
  runtime included (no browser: Google Chrome is installed on the machine)
  (0.1.29), systemd user unit, authenticated `faifoctl`, browser-approved
  device authorization and a durable zero-session workspace catalog. ADR 0119
  records the remote composition (one `MachineBackend` for the local socket,
  the hosted service and SSH; machine binding; connection states; the SSH trust
  decision); its local adapter `DaemonMachineBackend` is in `faifocode_remote`,
  and the SSH backend `SshMachineBackend` with its secret-free machine store is
  in `faifocode_remote_ssh_backend` (`ssh-transport.md`). Desktop composes a
  selected Linux machine through its backend (`apps/desktop/src/machine`,
  `MachineSelection`, `MachineCatalog`, `MachineWorkspaceView`): the sidebar,
  worktree picker, transcript, composer and approval/question cards follow the
  picker, Offline/Reconnecting render as ADR 0119 specifies, and a new remote
  conversation starts through `createSession` (agent-workspace.md, "Remote
  machines"). Scrolling up reads older transcript pages through the backend,
  with large events reassembled first (live ones too); rename runs on every
  route, fork where the daemon's hello offers `session.fork` and through the
  Hosted service, and archive where it offers `session.archive/1`. Not yet on remote
  machines, each shown disabled with its reason (ADR 0119, "Parity of
  conversation operations"): archive through the hosted service. Attachments stage through
  SSH and the encrypted hosted service outbox for existing conversations. Remote transcripts render through This Mac's rich renderer in
  transcript-only mode (faifocode#598); file actions that need this Mac's disk
  say why they are unavailable.
  `tests/MachineEndToEndTest.cpp` drives this window end to end (#419): over SSH
  against a real daemon behind a loopback sshd with FakeCodex, and over the hosted service
  against the loopback hosted service of `tests/daemon/SyntheticRelay.h`, including a
  worktree that turns from pending to verified, a create queued while the host
  is away that completes through `commandCompleted`, and an outage on each route
  that shows Reconnecting/Offline and recovers without falling back to This Mac.
  See `linux-headless-daemon.md`
  for coverage and acceptance.
- Conversation and linked-worktree visibility can be archived without
  deleting history or stopping an active turn. The daemon deletes a
  conversation 30 days after it was archived (ADR 0100). Archived items are restored only
  from Settings; active archived conversations retain an explicit Stop action.
- Conversation fork (ADR 0016): "Fork this conversation" in the conversation
  name and transcript right-click menus copies an idle Codex or Claude
  conversation through the provider's native fork and a journal copy. Cursor
  has no fork operation; forking from an earlier message is not offered yet.
- Worktrees have no workspace of their own (ADR 0111); conversations create
  and switch them. Settings is a full workspace page rather than a modal popup while
  continuing to reuse the public FaifoCode settings controls and persistence.
- Streaming presentation is coalesced, offscreen Markdown work is deferred, and
  an anchored live response can retain its displayed source while the user reads
  above the bottom. Inactive session/view data use soft count/text budgets.
- Single-product packaging embeds the daemon beside the macOS application,
  advertises its product version during IPC authentication, and replaces an
  older idle daemon without interrupting active turns.
- Atlas process, WebView, private bundle index, bounded asynchronous library
  thumbnails, stable bundle/flow context, and last-valid recovery under
  `modules/atlas`, with metadata verification for delayed filesystem events and
  the KetAtlas CLI consumer pinned to 0.5.0. The library grid adapts between one,
  two, and three columns at desktop workspace widths.
- The desktop mock's ten screens support KetAtlas 0.5.0 opt-in Light/Dark sync
  without reloads or persisted theme overrides; disabling sync restores each
  mock screen's product/system preference. This does not synchronize native Qt
  appearance with the viewer.
- AI-assisted Atlas creation with a compact builder conversation, automatic
  KetAtlas output instructions, and in-tab preview activation.
- One public MPL 2.0 repository builds FaifoText (Lite, `core/`) and FaifoCode
  (Pro; ADR 0029).
- Desktop product zoom scales fonts, spacing, control heights and icons together;
  appearance saves synchronize open windows and refresh chat monospace fonts.
- Shared appearance settings from FaifoCode are applied across the private
  shell, including editor/diff views, Markdown preview, and both standard and
  Agent Workspace terminal surfaces.
- Deterministic Pro integration suite on macOS and Linux CI.
- Layered Qt, FetchContent, compiler-object, and build-tree caching.
- Product, identity, repository, licensing, and remote-system direction in docs.
- Connections workspace for Ketsuite sign-in through the system browser, machine enrollment,
  QR-confirmed mobile pairing, device revocation, and reconnect visibility.

- Bundled browser, fewer calls: `browser.open` and `browser.act` can return the next snapshot
  (`observe`), and `browser.act` can run up to 10 node actions of one snapshot (`actions`) with
  a wait condition (`then`). Claude's browser calls read in the transcript like the other
  providers' instead of each showing as "Opened website". Fewer model round trips with a live
  provider have not been measured.

## Planned

- Provider-neutral, daemon-owned background jobs: accepted contract in
  [ADR 0127](decisions/0127-daemon-background-tasks.md) records the leader-defined
  registry, executor/lease, transactional completion and owner-wake contract.
  The runtime foundation includes transactional registry/output/quotas and native
  macOS supervisor/lease and a delegated, isolated Linux cgroup executor,
  permission/IPC/managed-child integration and durable owner-wake implementation
  with isolated and fake-provider tests. The Ubuntu arm64 reference guest passes
  real-helper crash/cleanup, Host/IPC and staged-runtime checks; Linux admission
  still requires its documented systemd/namespace capabilities. Provider migration
  (including enforced Claude blocking), shared UI
  and integration acceptance remain gates; this is not a completed product claim.
  [ADR 0143](decisions/0143-managed-agent-fork-and-continue.md) (proposed) lets a managed agent
  fork its owner, continue an earlier child and work in its own worktree, with children listed
  under their owner. Its first three phases are implemented: `background_task_continue` sends
  an ended agent job's child its next job; a job can fork its owner at acceptance or work in a
  worktree of its own, removed when it ends clean; agent jobs nest two levels deep and a fork
  starts none; the catalog names each child's owner, the sidebar lists children under it, and
  the child's transcript says who started or continued it. The agent guidance says when to
  continue, fork or start fresh and which children may run at once. The owner's transcript
  card for a child and the measurement on the default Claude model and Codex remain.

- Agent teams ([ADR 0114](decisions/0114-agent-teams.md), epic #450): a leader, one
  to ten developers and up to three Claude reviewers on one goal, with tasks, lanes, per-task
  review, decisions on the team page and a digest instead of status messages. Each
  step of #450 moves its part to Implemented.

- Cache/payer-aware automatic compact-window selection and UI policy/reason
  controls, based on actual runtime retention and occupancy rather than a shared
  timeout. Native boundary-only compaction needs provider capability verification.

- Linux machine follow-ups to #419: the hosted service entitlement issued by
  the private auth service (Desktop fails closed until a session names it, D-4), and
  configuring the pinned release public key that enables installing or updating the
  daemon over SSH in production builds (ADR 0124; see `linux-headless-daemon.md`).
- Deployment and production operation of the versioned cloud Control API.
- Entitlements and organization-aware session policy beyond personal workspaces.
- KétRouter client integration and cloud services.
- Push/background delivery and a lower-latency hosted service transport beyond bounded
  authenticated polling.
- Remote Desktop and mobile clients may read events over an encrypted peer connection or the
  daemon's message socket instead of events stored by the hosted service; an offline host leaves
  clients with their own cache. What the daemon does and the limits clients follow are in
  [serving remote clients](remote-clients.md).
- Computer use follow-ups ([ADR 0030](decisions/0030-faifocomputer-agent-app.md)):
  Codex (per-conversation MCP binding), before/after thumbnails in the
  transcript, minimized windows and other Spaces, shortcuts
  that need a key window in background apps, and Windows.
- Windows Pro CI: the `pro-windows` job of the build workflow builds and tests the Pro tree
  on pull requests into `develop` and `main`, like the other native jobs, leaving out the tests
  named in `tests/ci-excluded-windows.txt`, none at present (see [testing](testing.md)). The daemon is
  ported in source (named-pipe IPC with per-user access, DACL-protected state, DPAPI credentials,
  Job Object process trees; see [daemon architecture](daemon-architecture.md)) built with
  MSVC and covered by the Windows tests listed in [testing](testing.md). Managed background
  `process` tasks run through the job executor in Job Objects
  ([Windows process jobs](decisions/2026-12-22-windows-managed-process-jobs.md)); they are not a
  sandbox, and `explicit_shell_command` there is one line of `cmd.exe`. Known limits: provider
  script fixtures and the Claude sidecar tests are disabled there, and a Codex `.cmd` wrapper
  without a resolvable `codex.js` refuses arguments containing quotes or percent signs.
- Windows updates ([Store ADR](decisions/2026-12-08-windows-store-msix.md), 2026-12-24):
  Windows ships through the Microsoft Store only. The Store package checks, downloads and
  installs from inside FaifoCode, waits while agents, jobs, terminals or a paired device's
  session run, and updates an idle engine with no window. An engine whose install the Store
  never answers leaves without taking work again and is started again. Not tried against the
  real Store, which needs a published package. Before Windows 11 24H2 an update the Store
  starts by itself still closes a running FaifoCode, and an install that goes on after
  FaifoCode stopped waiting may close the engine started meanwhile.
- Windows Pro desktop (MSVC 2022, Qt 6.11, Ninja): `cmake --preset dev` configures and builds
  `FaifoCode.exe`, `faifoengine.exe`, `faifoctl.exe` and the Pro test executables.
  Started headless over ssh (`QT_QPA_PLATFORM=offscreen`), `FaifoCode.exe` stays up, auto-starts
  `faifoengine.exe` and the daemon creates its state under `%LOCALAPPDATA%`. POSIX-only runner
  code (`apps/runner` and the peer-session runner suite) is not built on Windows; computer use reports itself unsupported and the daemon stores credentials with
  DPAPI. MSVC links with `/INCREMENTAL:NO` to keep build trees small.
  Checked in a real window on 2026-12-23, on a GitHub `windows-2022` runner (Windows Server 2022,
  `windows` platform plugin), at 100% and at a 150% simulated with `QT_SCALE_FACTOR`, in light,
  dark and follow system: the main window and its native title bar, editor, terminal
  (PowerShell 7), an empty Agent Workspace conversation, Settings (no computer use section),
  Connections and phone pairing with synthetic data, the Atlas list and Spotlight. The Attention
  and team pages were checked from their test captures. The title bar follows the app theme;
  Windows 10 and Server only repaint it on an activation change, which the app replays.
  Checked the same day on a Windows 10 22H2 machine over Remote Desktop (one monitor, 100%):
  moving, resizing down to the minimum size, maximising, minimising and snapping by dragging and
  with the Windows key and arrows; switching the Windows light/dark setting while the app runs;
  typing Vietnamese with UniKey (VNI) in the editor, the message composer and a page inside the
  Atlas WebView; installing KetAtlas from the app and using an opened Atlas in WebView2. Three
  faults found there are fixed: opening an Atlas left the app's frame drawn inactive, after a
  Windows theme change tooltips drew the system's text colour on the kit's panel, and the path
  hints of the sidebar, explorer, source control and worktree menus used `/` instead of the
  system's separators (another machine's paths are shown as that machine gives them).
  Not checked: the Windows 11 frame (the machine runs Windows 10), changing the display scale
  while running and several monitors (not possible in the Remote Desktop session), and an Agent
  Workspace turn with a provider (checked later, below).
  An opened Atlas keeps KetAtlas's own theme on every platform.
  On Windows and Linux, Help > Report a Problem or Inappropriate AI Content opens the support page
  in the browser and sends nothing with it. When Git is not found, Source Control says so and how
  to install it, in both editions, instead of reporting no repository.
  Off macOS the app repaints its machine name and quick search keys.
  Since that check the Pro main window draws one 44-point band in place of the native title bar
  and menu row, with the menus behind ☰, Alt and F10 ([architecture](architecture.md)). View >
  Hide Sidebar is Ctrl+Alt+B on Windows and Linux (⌃⌘S stays on macOS). The
  frame checks above were made on the native title bar. The band was checked on the same
  Windows 10 machine over Remote Desktop: moving, double-click maximise and restore, resizing
  from the four edges, snapping by dragging and with the Windows key and arrows, the minimise
  and close buttons, opening menus with Alt and F10, interface zoom 90%, 100% and 125%, full
  screen, distraction-free and the compact window, and switching the app to dark while Windows
  stayed light. The menu and header tooltip no longer have black corners.
  Not checked: the Snap Layouts flyout and the Windows 11 frame.
  Live Claude turns were checked on 2026-12-25 on Windows 10 Pro 22H2, with a normal Pro build of
  `integration` at 6baf1a087 installed with `cmake --install` (not the MSIX package), not signed in
  to a Faifo account, Claude Code already installed and signed in, model Haiku 5.5, Workspace
  permission mode, four turns. The app found Claude Code although its `PATH` did not list the
  install folder. Seen working: the reply appearing progressively; a file read and edit; the
  permission prompt answered with Allow once; the change in Source Control; Attention listing the
  conversation under Needs reply and then Unread results; a PowerShell command whose Vietnamese
  output, bold and monospaced text render correctly; and a 120-second foreground command that ran
  to completion (without a permission prompt), after which Claude Code and its child processes had
  exited. A finished conversation was still there after Windows restarted and the app was opened
  again, and FaifoEngine kept running after the app closed.
  Stop turn was tried once during a 120-second command, about 15 seconds after the command card
  appeared. The turn ended as interrupted about seven seconds after the click, the composer took
  text again, and the stopped turn was still shown after closing and reopening the app; Attention,
  empty before the close, then listed it under Unread results as Finished. The PowerShell command
  stayed alive: it ran for its full 120 seconds and exited about 99 seconds after the app showed
  the turn stopped.
  Both faults have since been changed, and the change is checked with a stand-in CLI only, not with
  real Claude Code. The command survived because Stop ended one process and Windows does not end
  its children with it; a shell that had already exited also cut the command off from that tree.
  The engine now keeps the Claude CLI and what it starts in a job object and ends the job before
  the turn reports stopped (see [daemon architecture](daemon-architecture.md)). A stopped Claude
  turn is now stored as interrupted rather than ready, so a client opened later shows it as
  Stopped instead of an unread finished result (all platforms).
  Still not tried with real Claude on Windows: the Stop button after that change, and running a
  turn with a Claude the user installed. The build above still carried the Claude Agent SDK;
  packages have since stopped carrying Claude, and the app runs the SDK and Claude Code pair the
  user installs under `~/.faifocode/claude/`.
  Not tried with a live provider: closing and reopening the app in the middle of a turn, Check again
  after a sign-in failure, the in-app terminal, the editor's code font, the MSIX package, a signed-in
  Faifo account and providers other than Claude.
  The `pro-windows` job runs the Pro tests that CMake registers on Windows, which are fewer than
  on macOS (see [testing](testing.md)).
- Cross-block native selection/accessibility mapping and physical-device
  CPU/frame-time/RSS evidence for the bounded transcript renderer. Giant bodies
  already use block rows and the active presentation window is capped at 300
  messages / 16 MiB with cursor-backed rehydration.
- Production signing, notarization, a hosted update feed and its signing key,
  complete Qt notices, and About metadata. The in-app updater itself exists
  (ADR 0019) but is disabled in builds without `FAIFOCODE_UPDATE_FEED_URL`.

Planned behavior is not an existing API. Do not build code against a diagram or
future directory without first defining and testing its contract.

## Known structural debt

- `apps/daemon/src/teams/TeamCoordinator.h` exceeds 1,000 lines because it still owns
  the shared coordinator and host contracts used by the split team implementations.
  Keep behavior in its owning implementation and extract cohesive contracts when
  their callers can move together.
- `modules/ai/src/agent/qml/AgentWorkspace.qml` remains over 2,000 lines after
  header, empty state, status notice, run status, restore overlay, sidebar, and
  question card extraction. New work should continue extracting cohesive
  transcript, composer, and attachment components instead of extending the
  monolith.
- `CodexAppServer` keeps a direct codex app-server transport that only tests use
  (26 constructions in 8 Agent Workspace test files); the application always goes
  through the daemon. Its transports are separate translation units, but about 20
  `usesDaemon()` branches in the `AgentSession*` sources still serve only that test
  path. Retiring it means moving those tests onto a daemon fixture first.
- FaifoText (`core/src/app`) and FaifoCode (`apps/desktop/src/app`) each have their own
  `faifocode::MainWindow`, carried over from the two-repository era (ADR 0029). Shared
  behavior moves into `core` libraries one slice at a time; the Language, Line Endings
  and Encoding controls are `DocumentFormatControls` (`core/src/editor`). Search
  (`MainWindowSearch.cpp`, 78 of about 360 lines differ) is the next slice; Documents,
  Navigation and Panels have diverged and need their differences reconciled before they
  can be shared.
- Several test translation units exceed 400 lines. Split reusable fixtures and
  scenario groups when adding coverage, while preserving readable test intent.
- Unsigned developer packages are implemented, but signing, notarization, and
  compliance automation remain release blockers; see `licensing.md`.
- The daemon owns active Codex processes. Desktop terminal processes stay in the public CM
  runtime by [decision](decisions/2026-12-22-terminal-phone-watch.md); watching one from
  a paired phone is designed there and not implemented.
- Windows screen readers can lose the menu bar while a Quick view is embedded with
  `QWidget::createWindowContainer` (Agent Workspace and its header bar). Qt's
  `QAccessibleQuickWindow::parent()` answers the application, so the UI Automation
  provider's next-sibling step leaves the embedded view for the main window again and
  the tree repeats. The broken parent is reproducible offscreen on any platform; Narrator
  itself has not been tried, and no workaround is implemented.

## Supported verification

- Local macOS development with Qt 6.11+.
- GitHub Actions on macOS and Ubuntu.
- Offscreen deterministic Qt tests by default.
- Opt-in native and authenticated smoke tests documented in `testing.md`.

## CM document modes and terminal refresh

The terminal records commands, their output and exit codes, and the shell's directory for zsh,
bash and fish (#602, [ADR](decisions/2026-12-22-terminal-shell-integration.md)). Nothing shows them
yet; the features of #599 build on them. PowerShell and cmd have no script.

With Cmd (Ctrl outside macOS) held, the terminal underlines the file, web address or OSC 8 hyperlink
under the pointer, and a click opens it (#607, [ADR](decisions/2026-12-23-terminal-links.md)): a file
at its line in the editor of FaifoCode and FaifoCode Pro, or in its default application from
FaifoTerm. In a terminal of another machine only web and mail addresses open. Folders are not links,
and the editor goes to the line but not the column.

Desktop consumes the CM terminal with search, selection, clear scrollback and restart controls. Markdown opens in an embedded Preview by default; the floating Preview/Source control is centered horizontally, 100 logical pixels above the document bottom. Source Control keeps Diff as the default and adds Preview/Source for the right-hand Git revision. Content width is capped at 960 px; switching retains the rendered preview and source undo/cursor state.

### Desktop transcript Atlas alignment

The native transcript now follows the desktop Atlas request → actions → final-answer
layout. Consecutive commands, supported reads, searches and edits within a turn share
one collapsed activity summary. Expanding it shows concise individual actions; file
paths and diffs open only when the reader expands that edit. Evidence, questions,
provider notices and user messages keep their own visible rows. Public commentary and final answers remain visible in live and history projection;
private reasoning stays hidden. Both retain streaming and bounded viewport behavior.
User requests use the Atlas label, bubble, column gutters and spacing; final answers
have copy beneath them without a repeated provider heading. Browser URLs expose Open.
Deferred command details can fall back to retained canonical source with hash validation.

The edits in the existing large AgentMessageModel, session notification/state files,
TranscriptMessage and TranscriptView are limited to their existing projection, payload
resolution and presentation responsibilities. Splitting their lifecycle ownership is
outside this visual alignment and would increase the scroll/streaming regression surface.

Desktop outgoing messages use a darker primary surface (1.35 darkening factor) with white text, content-sized width,
12-point horizontal padding and no visual author row. They cap at 80% of the
reading column and collapse after 20 lines with a reversible Show more control.
Activity rows read as the mock's steps: one line with a short title ("Read", "Ran" or a
command's description) and what the step acted on beside it, every grouped step keeps its
kind's icon, and a failure adds a line with its exit code and duration while the group
summary stays neutral. Provider items map to the mock's step titles: Codex command actions
read as Read, Searched code or Listed files; Codex web actions as Opened a page or Found in
page; Claude Write, Edit and MultiEdit as file changes with line counts; MCP tools as
"Used server: tool". A turn that edited files closes with the mock's changed-files card
above its end: its file-change rows and its daemon groups' `files` (ADR 0022), merged by path;
a row opens the file's diff and Review changes opens Source Control. A steer stays in its turn,
counts the daemon could not tell show no numbers, and a list a group cut short (50 files) reads
"N+ files changed" without totals. Its footer reads "Not committed", as in the mock, while
Source Control shows one of the files uncommitted in the conversation's checkout. Browser-open rows retain
an Open action. A provider failure reads as the kit's danger banner; on the latest failed turn,
while the conversation is idle, Retry sends that turn's prompt again as a new turn (not for
a prompt with images, one from another agent, or while the composer holds attachments). Composer block line-height matches
the transcript at 1.75; focused Qt tests cover Vietnamese single-line sizing and composer undo.

## Qt design mock

The design reference is the Qt Quick mock in `mockups/qt` (ADR 0033), built
from the Két Qt kit. It covers every screen and workflow of the frozen
`faifocode.ketatlas` with deterministic fixtures, and `--smoke` fails on any QML
warning. It is a standalone CMake project, not part of the Lite or Pro build.

FaifoTerm has its own Qt Widgets mock in `mockups/terminal` (ADR 0034).
It compiles the shipped terminal from `core/src`, runs a real shell, and draws
the window, colours and Porto Faifo Mono type from the Faifo Qt kit.

FaifoTerm's Inspector (`Cmd+I`, #610) edits tab and window titles, lists the processes on the
focused pane's terminal with confirmed signals, and shows its TTY, shell, size, scrollback and profile.
Titles are saved in window groups and across a restart. Active process and
Arguments in a title come from shell integration (#602).

FaifoTerm saves its open windows as a window group and opens them again (#612), from the Window
menu or at startup: place, screen, tabs, panes, profiles, folders and titles, without output or
running commands ([format](decisions/2026-12-23-terminal-window-layout-format.md)).

FaifoTerm reopens its windows after it quits, is updated or crashes (#613), with each terminal's
text, marks and bookmarks above a new shell in the same folder. Colors and running programs do not
come back. Settings turns it off, for everything or for the text of one profile; the text stays
on this computer ([storage](decisions/2026-12-23-terminal-resume-storage.md)).

Terminals have marks and bookmarks (#604): Return at a prompt marks its line, and the
Marks and Bookmarks menus (Edit in FaifoTerm, the context menu everywhere) mark, name,
jump, select between marks and clear back to one, in the focused pane. FaifoTerm uses
macOS Terminal's shortcuts, except for jumping between bookmarks: ⌥⌘↑ and ⌥⌘↓ select a
pane. The embedded panel only has ⌘↑ and ⌘↓ on macOS, because the editor's menus hold
the others. FaifoTerm saves marks with a terminal's text (#613); in the embedded panel they last as
long as the session.

With shell integration, terminals show each command as a block (#603): a sign in the gutter for
running, succeeded or failed, a line along its output, and its duration at the end of the prompt's
row; the tooltip adds the exit code. The context menu, and Edit > Command in FaifoTerm, copy the
command, copy or select its exact output, or place the command at the prompt again without running
it. Each command is also a mark for the jumps above, whatever the setting for Return says. Without
shell integration nothing is drawn. Text that Resume brings back is only text: its commands keep
their marks but are no longer blocks. A host can add
items for a command and for the selection. FaifoCode Pro adds **Send to Agent…** and **Send Selection
to Agent…** to its embedded terminals (#606): the user picks a conversation, the text waits in its
composer as an attachment, and nothing is sent until the user presses Send. Lite and FaifoTerm have
neither.

FaifoTerm closes several tabs at once with Close Other Tabs and Close Tabs to the Right, in the menu
of a tab and in the File menu, where they act on the current tab. They ask once when a tab to close is
running a command, in any of its panes, or when that is not certain. A shell at its prompt closes
without a question, also with background or stopped jobs. Close Tab, Close Pane, Close Window and Quit
do not ask.

FaifoTerm has Secure Keyboard Entry on macOS (#615): a remembered item in the
application menu, a lock in the tab strip while it is on, and secure event input
held only while a terminal window is active. The embedded panel does not have it.

FaifoTerm and, on Linux, FaifoText's terminal panel tell when a command of at least 10 s ends out of
sight (#605): a badge on the tab, a mark on an unfocused pane and a system notification that leads
back to it. The bell makes a badge. A setting chooses badge only or nothing, and the time. The CPU
comparison with the #600 baseline is still to be done.

FaifoTerm can be scripted with AppleScript on macOS (#616), and from Shortcuts through its Run
AppleScript action: windows, tabs, panes, commands and window groups
([guide](terminal-automation.md)). It has no actions of its own in Shortcuts (App Intents).

Core links the Két Qt kit (`FaifoQt::Tokens`, `Icons`, `Widgets`) into `faifocode_ui`
and requires Qt 6.8 (ADR 0035). FaifoTerm's window is the first shipped UI
drawn by it (#146): `faifo::Style`, the FaifoCode profile and `faifo::Appearance` replace
`ThemeManager` in that app only; Lite and Pro keep `ThemeManager` until #142. The rest
of the shipped UI moves to it area by area (#141–#167).

## Conversation repository selector design prototype

The Desktop Atlas now includes shared Desktop/iPhone repository-and-worktree
picker prototypes. Current repository stays first; a simulated acknowledged
selection moves the existing conversation to the chosen repository, updates its
header and scope, and promotes the sidebar group while retaining its draft.
The iPhone variant uses a two-step bottom sheet. Search, failed acknowledgment,
offline/reconnect and stale-catalog recovery are covered by focused mock tests.
See `faifocode.ketatlas/README.md` for fixtures and evidence.
The approved flow is implemented in the native Qt picker and SwiftUI companion.
Acknowledged switches preserve the conversation anchor/draft, regroup the sidebar
and update Files/Source Control and file search. Local repositories include both
recent folders and the daemon’s enrolled catalog. Cross-repository remote use
requires the companion hosted service target-grant authorization update; deployment and
installed-bundle verification remain separate from source/build verification.


The unreviewed UI stack adds local Desktop release of explicitly selected held
agent messages (#130 / #163). The daemon authenticates the UI, checks message IDs
and conversation generation, persists authorization/claims, queues busy receivers
and reconciles a journaled input after restart before any repeat invocation.
The transcript action observes status without granting authorization; only a
click may start a turn. This does not add conversation Plan/harness behavior,
remote mobile authorization or an installed daemon update. ADR 0027 documents
the protocol and limits; tests use fake providers only.

Completed assistant Markdown links to local Atlas manifests now render compact
result cards with current manifest counts and explicit Edit/Open actions. The
receipt identifies a linked artifact, not successful preview validation. Invalid,
missing, oversized or out-of-worktree manifests are unavailable; ambiguous
relative links after a context change are blocked. No provider invocation is
required to inspect a receipt.

### Linux conversation attachments (#623)

Remote conversations stage files and clipboard images through the machine-neutral
backend over SSH and the encrypted hosted service outbox. Uploads advance only after each
begin/chunk/commit result is confirmed; hosted service `queued` receipts wait for
`commandCompleted`. Ready attachment IDs accompany start/steer, and failures remain
visible in the draft. Per-file limits match the local workspace; daemon draft quotas
remain authoritative. A first message prepares its
conversation before staging (ADR 0122). The Agent Workspace of a machine's workbench
(ADR 0144) stages a message's images when it is sent; see `docs/agent-workspace.md`. See ADR
0119 for lifecycle and protocol details and ADR 0007 for staging limits.

## Team routing and host evidence (pending review)

The daemon has a versioned evidence-gated risk routing model and coordinator API
(ADR 0129). Explicit same-team leader decisions can record advisory, verified
low-risk or reviewer routes without manufacturing reviewer verdicts or completion.
Authenticated agent tools add host receipt verification and explicit leader route
decisions. The first independent semantic validator proves only mechanical plain
prose reflow; unknown/code/material changes remain on the reviewer route. Receipts
come from fixed host checks at the exact task revision, never caller risk/pass
assertions. See [team-risk-routing.md](team-risk-routing.md). The Ready/completion
consumer is implemented under [ADR 0134](decisions/0134-exact-head-task-completion.md)
and awaiting independent review: verified leader acceptance moves its exact
head to Ready, while unsupported proof queues independent review. Durable daemon
acceptance is separate from receipt lifetime and is revalidated against current
policy and host merge facts. A route grants no user permission and cannot invent
a reviewer verdict or complete a task by itself. General semantic verification remains separate work;
there is no automatic cleanup capability.

## Bounded review lifecycle (pending review)

[ADR 0132](decisions/0132-bounded-review-arbitration.md) defines structured findings,
leader arbitration after the automatic content rounds and separate source
interruption handling. Max review passes is the owner's limit, and every pass up to it runs
automatically ([decision 2026-12-08](decisions/2026-12-08-max-review-passes-run-automatically.md))
([decision 2026-11-30](decisions/2026-11-30-owner-review-pass-limit.md)): the leader grants
a further pass only below it, the user answers a `review_pass` decision for one beyond it,
and the last allowed pass keeps minor findings on the task instead of blocking it. The setting
may also be Unlimited (`teams.review_unlimited/1`): blocking findings keep going back until
none blocks, within the team's automatic turns ([ADR 0114](decisions/0114-agent-teams.md)). The implementation adds exact-revision consumer guards and separate host recipes
for nonmandatory prose line-width fixes and unchanged outside-task preference
deferrals over base/reviewed/current immutable Git objects. Unsupported, mandatory
or material changes still require reviewer. Native validation follows
`docs/testing.md`; independent review remains pending. This is not general
automatic finding closure or resource cleanup.
