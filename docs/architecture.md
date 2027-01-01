# FaifoCode architecture

## Boundaries

Linux remote-host topology is specified in
[`linux-headless-daemon.md`](linux-headless-daemon.md) and ADR 0022. The server
runs the daemon independently; remote clients use the encrypted Control
hosted service. `faifocode_remote_control` prepares a Qt client backend without changing
Desktop UI or its current local-daemon composition.

```text
Qt application shell
    -> editor adapter
        -> Scintilla + Lexilla
        -> native persistent typography settings
    -> document core
    -> workspace explorer
        -> QFileSystemModel (lazy directory loading, no content index)
    -> Agent Workspace (lazy pane; its sessions load at start for the sidebar)
        -> Qt Quick scene graph (Metal on macOS)
        -> virtualized chat transcript and repository/conversation sidebar
        -> per-worktree conversation registry
            -> one long-lived Codex app-server JSONL process
            -> persistent Codex thread id per worktree
        -> contextual editor or terminal panel (closed by default)
    -> Git service
        -> system Git CLI via short-lived asynchronous processes
    -> terminal panel (lazy)
        -> libvterm screen and keyboard model
        -> PTY process backend
            -> forkpty (macOS/Linux)
            -> ConPTY (Windows 10 1809+)
    -> reusable settings shell from FaifoCode
        -> shared appearance snapshot and built-in theme preview
        -> private pages remain consumer-owned through SettingsPage
```

- `apps/desktop/src` owns windows, menus, tabs, and user interaction.
  `RepositoryRouter` routes repository and file activation to the window owning
  the file's exact linked worktree, using the Git common directory as repository
  identity. Its local-socket request validates the worktree identity and file
  existence before switching a window, opening the file, or requesting its diff.
  A window registers after opening a folder. The Git lookup behind that
  registration runs on the router's own bounded pool, which drains when the
  router is destroyed, and only the window's latest folder is registered, so
  opening a folder never waits for Git.
  Desktop repository pickers use a separate disposable SQLite metadata cache
  for immediate names, with Git validation in the background. IPC routing
  trusts cached metadata only when the identity lookup times out, and only if
  the checkout owning the path still belongs to the cached identity
  ([ADR 0004](decisions/0004-repository-navigation-metadata-cache.md)). Batch reads (the sidebar's recent
  repositories) share one SQLite connection. Those validation jobs run on a window-owned
  bounded thread pool, which is drained before child services and QApplication
  tear down so Git processes and SQLite connections cannot escape shutdown.
  See ADR 0004. Conversation-owned worktrees use a second desktop SQLite map
  (`conversation-worktrees.sqlite`) written at conversation create and turn
  completion; see ADR 0010. The daemon journal is not the source of that map.
- `core/src/editor` adapts Scintilla to FaifoCode concepts. Scintilla API calls must not
  leak into the application shell. Editor typography is normalized and persisted
  here, then shared with read-only diff views.
- The Lite window's editing commands beyond Scintilla's own (block comments, indent and
  outdent, copy and insert lines, save-time trim and final newline) live in
  `editor/EditorWidgetEditing.cpp`. A file's indentation is read when it opens
  (`editor/IndentationDetection`) and applies to that file until tabs or a tab width is
  chosen in View › Indentation; the status bar shows which one is in effect. Closing the
  Lite window records its folder, file tabs, active tab and carets in `QSettings`
  (`session/*`), and a launch without a file or folder reopens them
  (`app/MainWindowSession.cpp`). Auto Save saves titled files a second after the last
  edit, as typed, and never asks where to save an untitled one. With hot exit on (the
  default), closing writes every tab with unsaved changes, untitled ones too, to a
  `backups` folder under the application data location instead of asking, and the next
  launch reopens them with those changes, also when it was given files to open. A quit
  deletes only the backup files the last saved session lists, so another process with
  its own settings never removes them.
- The gutter's change bars compare the buffer with the file's staged copy, which
  `GitService::requestBaseContent` reads with `git show :<path>`; a new file counts as
  all added, an ignored one or one outside the repository has none. The comparison
  (`editor/LineChanges`) runs in the editor a moment after typing stops and is skipped
  for large and hibernated files. The bars share the bookmark margin.
- In the Lite window a single click in the Explorer opens a preview tab, which the next
  preview replaces until the file is edited, its tab double-clicked or the file
  double-clicked. The kit's tab bar has no italic title yet, so a preview tab looks like
  any other.
- Edit › Keymap lays the shortcuts of VS Code, Sublime Text or JetBrains over the Lite
  menus (`app/Keymap`). Each preset lists only the commands whose keys differ, by menu
  path, with macOS keys where that keymap differs; a command keeps its own keys unless
  the preset gives them to another command. The choice is stored as `keymap/preset`.
- Lite and Pro share a local clangd client in `core/src/editor` for C/C++ Go to
  Definition. The client starts on demand when it can find clangd and a compilation
  database, with the source file's own Git worktree as the language-server root.
  It sends the source buffer and modified C/C++ buffers in that root over stdio,
  uses UTF-16 positions, and discards cancelled responses and replies to changed
  source buffers. Starting the server has 30 seconds and each lookup 8. The
  existing declaration index and text lookup remain available
  when the language server is unavailable ([ADR 0135](decisions/0135-local-clangd-definition-navigation.md)).
- Editor hover (`core/src/editor/EditorHover`) answers from the file itself: for
  TypeScript and JavaScript the lexer keeps a tree-sitter tree of the buffer (FaifoCode
  Syntax), whose locals resolve a name to its declaration, doc comment and type
  annotation, and colour parameters apart from other locals. An imported name (or
  `ns.member` of a namespace import) shows the declaration as written in the module
  it comes from: `core/src/codeindex` resolves the specifier as the TypeScript
  compiler does (relative paths, tsconfig `paths`, workspace and installed packages)
  and reads the module's exports from a SQLite store keyed by the Git blob id of the
  file's content (`DeclarationStore`, `<cache>/FaifoCode/declarations.sqlite`). A file
  whose content is not stored yet is parsed when a hover needs it, so the store never
  goes stale, identical files in any worktree or commit are stored once, and nothing
  runs in the background. No language server is started for hover. The card is the
  Faifo kit's `HoverCard`
  ([ADR 0137](decisions/0137-editor-hover-tree-sitter-locals.md),
  [ADR 0138](decisions/0138-cross-file-hover-declaration-store.md)).
- `core/src/core` owns documents and persistence. It must not depend on Qt Widgets.
  A `Document` remembers the size and SHA-256 of the bytes it last loaded or saved.
  Saving over a file that changed since then (an agent's edit, a branch switch) asks
  to overwrite, reload or cancel (`editor/DiskChangePrompt`). Clean tabs are refreshed
  when the app becomes active. In Pro that starts once Qt has finished the focus change,
  one pass at a time: a machine's files are asked about in a nested event loop, in which a
  tab or window may close. Reloads detect the encoding again unless the user chose
  one. Files above 256 MiB are refused. Text is loaded with an explicit length, so NUL
  bytes survive a save. A hibernated tab stays read-only until its file is read again,
  and Save or Save As reads it first and refuses if that fails.
- `core/src/workspace` owns the lightweight file tree and filesystem actions. It
  discovers entries only when folders are expanded and does not build an index.
  Quick Open and Search list a Git working tree with
  `git ls-files --cached --others --exclude-standard`, so `.gitignore` decides what
  they cover; other folders are walked without hidden, dependency and build folders.
  Explorer renames retarget open tabs, and trashing closes clean tabs of that path.
  Dragging an entry onto a folder moves it (Option or Ctrl copies), files dropped from
  another application are copied in, and Copy, Cut and Paste use the system clipboard's
  file URLs (`workspace/FileTransfer`); a moved entry retargets its tabs as a rename does.
- A link is a symlink or, on Windows, an NTFS junction or any other reparse point that
  names another path (`core/src/core/PathLinks`); cloud placeholders and `.lnk` files are
  not links. Removing a tree never follows one: the link goes and its target stays.
  Copying or moving a folder recreates the links inside it, and fails, keeping the
  original, when the system refuses to create one. Workspace listings, Search and
  Replace do not go through links.
  Search decodes files as the editor does. Replace All is off when results reached
  the match limit. Its file globs match a name anywhere when they have no slash, and a
  glob with a leading `!` leaves the files it matches out.
- `modules/ai/src` owns the GPU-rendered Agent Workspace shell. QML consumes semantic
  `FaifoTheme.t` tokens and kit recipes under the shared `faifo::Appearance`; it does not own file persistence,
  terminal processes, or editor state. Its Quick views load through `loadQmlView`, never
  a first `QQuickView::setSource`, which can deadlock with Qt's QML loader thread. `AgentSessionManager` owns the transcript
  and per-worktree lifecycle. Its `CodexAppServer` compatibility facade maps the
  existing UI lifecycle to the authenticated `DaemonClient`; only the daemon
  owns Codex JSONL transport and provider processes. Switching worktrees or
  conversations changes the visible session without stopping turns elsewhere.
  The Qt Core-only `agent/ConversationTitle.h` rule is shared with the daemon
  so both clients and durable sessions derive the same short first-request title.
- `core/src/git` owns read-only repository discovery, status/diff requests, porcelain
  parsing, and linked-worktree discovery. It never stages, commits, or changes
  the checkout. The Pro desktop shell separately owns the Agent Workspace's
  narrowly scoped `git worktree add -b` process, including bounded output and a
  timeout. Pro desktop and daemon use the same linked-worktree removal checks
  before running `git worktree remove` and then `git worktree prune`. The public
  Git service remains read-only.
- `core/src/terminal` owns the embedded terminal surface, VT state, scrollback, and
  process transport. `PtyProcess` keeps one public API and delegates to a
  `PtyBackend`: `PtyBackendPosix.cpp` (forkpty) or `PtyBackendWindows.cpp` (ConPTY, chosen by
  CMake per platform). The Windows shell is `SHELL` if set, else pwsh, powershell, then cmd.
  A host may pass its own backend through `TerminalPanel`, `TerminalTab` or `TerminalSession`;
  `PtyBackend.h` holds its contract (late start, lost connection, replay, detach). Pro uses
  it for Linux machines: `DaemonPtyBackend` (`modules/remote/src/terminal`, target
  `faifocode_remote_terminal`) speaks `pty/1` over the machine's `DaemonClient`, and
  `MachineTerminals` (`apps/desktop/src/app`) gives it to the window and offers the shells
  that outlived one. `TerminalSessionReplay.cpp` reads the output that a backend kept: the answers
  the parser would type, the bell and `commandFinished` are held back, and old output is read in
  the grid it was written for, within `PtyGridLimits`, without resizing the program. Output that was
  only missed announces its commands and rings at most once, when all of it was read. `takesInput()`
  tells whether the terminal runs, is connected and is not reading old output.
  `TerminalSession` also reports what the shell says about itself (OSC 133 and OSC 7;
  [ADR](decisions/2026-12-22-terminal-shell-integration.md)):
  - `currentDirectory()` and `currentDirectoryChanged`: the shell's directory, empty while it is on
    another computer. The path is not checked.
  - `commands()`, `commandsChanged` and `commandFinished`: each command with its prompt row, output
    rows, text, exit code and times. Rows change with scrolling; `id` does not. Rows are -1 when they
    are not kept and while the alternate screen shows. A command has its record, with its text, from
    the moment it starts: `commandsChanged` tells so, and `isRunning()` holds until `commandFinished`,
    which also comes when the next prompt or the end of the shell is all that says it ended. When a
    terminal of another machine is lost (`failed`), its command is closed without `commandFinished`.
    `startedAt` may be unknown, and `finishedAtIsExact` is false when the end was only noticed later;
    show a duration only when `hasDuration()`, which needs both.
  - `commandBlock(id)`: a command with the text of its output as it was printed, read when asked for.
    `outputIsComplete` is false when its start left the scrollback. `TerminalPanel::setCommandActions`
    and `TerminalView::setCommandActions` let a host add items to a command's menu; each gets that
    block after the user chose it, and must treat it as untrusted text. `command.directory` is what
    the shell had reported when the command started; empty means it reported nothing, and it is never
    guessed from where the shell was started.
  - `TerminalView::selection()`: the selected text, with its command only when the whole selection is
    inside that command's output. `setSelectionActions` on the panel or the view adds a host's items
    for it to the context menu. FaifoCode Pro uses both for Send to Agent
    ([Agent Workspace](agent-workspace.md#text-from-a-terminal)); Lite and FaifoTerm add nothing.
  - `lineAt()`, `rowOfLine()` and `linesMoved`: ids for lines, for anything that has to remember one.
    An id survives output and trimming; apply the `TerminalLineMap` of each `linesMoved` to it.

  Links ([ADR](decisions/2026-12-23-terminal-links.md)): `findTerminalLink()` looks at one cell, and
  only while the user holds Cmd (Ctrl outside macOS) over it. `TerminalLinkPolicy` is the only place
  that says what may open; it is given the session's directory and machine, and refuses every file
  of another computer. In a terminal of another machine it also refuses a web address that means the
  computer it opens on (`localhost` and names under it, loopback and unspecified addresses). A web or
  mail address goes to the system; a file comes out of
  `TerminalView`, `TerminalTab` and `TerminalPanel` as `fileLinkActivated(path, line, column)`.
  FaifoTerm gives it to the default application (`openTerminalFile`), Lite opens it in its editor
  (`openDefinitionLocation`), and Pro in `MainWindow::openResolvedTranscriptFile`, the way files of a
  transcript open.

  A title that a program sets is kept up to 4 KiB; a longer one is dropped. Before a paste,
  `PasteGuard` also counts characters that are not seen or change the direction of text (the joiners
  that emoji and scripts such as Arabic or Devanagari use do not count); the question writes them as
  their Unicode numbers and says when its preview is cut off. They are pasted unchanged.

  These come from program output, so they are annotations: nothing may be run, opened or sent only
  because a record says so. `TerminalOsc` parses the sequences, `TerminalCommandLog` keeps the
  records, and `ShellIntegration` starts zsh, bash and fish with the scripts in
  `core/resources/shell-integration`. It is its own Qt Core target, `faifocode_shell_integration`
  (`core/cmake/ShellIntegration.cmake`), which the Linux daemon links for the shells of `pty/1`.
  For a session with a `machineName()`, the directory is a path on that machine: do not open or
  read it here. `core/src/terminal/notice` turns finished commands and bells into badges and
  notifications for FaifoTerm and for FaifoText on Linux
  ([ADR](decisions/2026-12-23-terminal-command-notices.md)). A `TerminalPanel` has them only after
  `enableCommandNotices()`, which Pro does not call, so a machine's workbench has none either.
- `core/src/app/SettingsDialog` owns the reusable settings shell and
  public appearance persistence. `core/src/app/SettingsWorkspace` recomposes its
  live theme and typography controls as the Két settings page. FaifoCode shows it as a
  full page inside the window; the Pro `SettingsWorkspacePage` derives from it, adds its
  own sections and opens as the body of a large `faifo::Dialog` over the window
  (`SettingsWorkspace::showInDialog()`), while the hidden public host continues to own preview, validation,
  reset, and save behavior. Both editions embed Porto Faifo Sans and fall back to the
  platform UI face. Agent Workspace uses `FaifoTheme.fontFamily`, `FaifoTheme.t` and
  component recipe typography directly; it does not receive a host palette/type
  map. The host exposes only the configured editor mono family for transcript
  code and conversation numbers, and retains the HTML/Mermaid renderer palette.
  Shared Appearance theme/zoom changes reformat mounted documents and update QML
  without a per-view theme call. `TypeScale` remains a QWidget compatibility
  adapter to kit profile roles. Product geometry uses the same shared interface
  zoom through `chrome_geometry` in Widgets and `FaifoTheme.px` in QML. Saved
  snapshots publish to all live MainWindow instances before theme signals and
  propagate to editor, diff, preview and Agent Workspace terminal surfaces
  without duplicating persistence code.
  The private Archived page owns conversation/worktree visibility restoration;
  it stays open after restoring and can stop a still-running archived turn.
- The desktop shell has no Worktrees workspace (ADR 0111). Linked Git
  worktrees from the public read-only Git service feed the conversation's
  execution picker; creating a worktree and removing it with its conversation
  remain explicit private-shell workflows.
- Terminal creation is lazy. Hiding its panel only detaches the visible area; it
  does not stop the shell. The first implementation retains one session, while
  the planned session registry will retain one or more sessions per worktree.
- `modules/atlas/src` owns Atlas process/WebView integration and the private
  `AtlasIndex`. Process readiness accepts only a complete line naming the current
  attempt's selected loopback port; partial/truncated log suffixes and stop-time
  output cannot publish a new endpoint (ADR 0081). The index scans only the active
  workspace/worktree for exact
  `*.ketatlas/atlas.json` bundles; switching worktrees replaces its root rather
  than expanding into linked worktrees. Atlas descriptors retain screen IDs,
  titles, URLs, and resolved local paths for future per-screen audit, while
  KetAtlas itself reads HTML/CSS/assets on demand during audit and serve. When the
  index refreshes its watch set, unchanged watches remain registered so queued
  filesystem events survive asynchronous scan completion. A cheap metadata
  verifier polls the selected root and already indexed manifests without parsing
  or spawning Git; it schedules a normal bounded refresh when macOS delivers a
  filesystem event late or drops it under load. The active Atlas Builder applies
  the same bounded fingerprint fallback to bundle assets so preview changes do
  not depend solely on FSEvents. If the
  CLI is unavailable, `AtlasTab` owns the explicit, user-triggered npm install
  flow and executable picker. The conversation list offers an explicit 0.6.1
  update after a managed-viewer version error. Opening an Atlas never installs
  software by itself. `ketatlas` and `npm` are looked up first in the Settings or
  `FAIFOCODE_KETATLAS_CLI` override (`ketatlas` only), then in PATH, then in
  Homebrew, then in each `~/.nvm` Node version from the newest version number
  down (`AtlasProcess::toolSearchPaths`).
- A conversation header opens an Atlas list in the Agent detail tabs. The sidebar
  has no Atlas destination. `ManagedAtlasViewers` launches KetAtlas 0.6.1 in
  managed mode for explicit external-browser viewing. A renderer sidecar triggers
  a per-launch permission dialog showing its resolved executable, arguments and
  working directory; it never grants execution by its presence. Both desktop
  entry points and the install retry use this shared gate. View static, Escape or
  closing the dialog launches without the renderer; Stop cancels a pending launch.
  Approval is not saved, and exact manifest/sidecar bytes and canonical paths are
  checked again immediately before launch. See
  [ADR 0128](decisions/0128-atlas-renderer-per-launch-consent.md).
  Remote daemon viewers use static mode; their start/reattach requests have no
  host-side renderer permission handoff and expose only the viewer origin.
  The registry tracks running viewers
  across worktrees, and stops them on a browser close or FaifoCode Stop command.
  Edit opens the existing in-app Atlas Builder in the current worktree.
- In a Linux machine's workbench the Atlases are the machine's
  ([decision](decisions/2026-12-22-linux-machine-atlas.md)). `AtlasIndex` asks the
  machine's daemon instead of reading this disk, and `MachineAtlasCopies`
  (`modules/atlas/src/machine`) keeps one private copy of each open bundle in the app's
  cache folder. The tab, the Builder's preview and the browser viewer serve that copy with
  the local KetAtlas and `--read-only`; a renderer the bundle names never runs. An Atlas is
  identified by its machine and its path there (`AtlasDescriptor::atlasId`), and the served
  folder is a separate value. `MainWindowMachineAtlas.cpp` connects the copies to the
  window's `DaemonClient` and adds the open bundles to its one `fs.watch` set.
- Completed assistant messages can show compact Atlas result cards from explicit
  local Markdown links to `*.ketatlas/atlas.json`. The original message remains
  the receipt source for live and replay; code blocks, raw HTML, remote URLs and
  filesystem discovery do not create receipts. Parsing is bounded to 128 K characters and
  eight distinct links per message. This attributes a link to the conversation,
  not proof that the conversation created or validated the bundle.
  The desktop composition reads manifest metadata through `AtlasIndex` (4 MiB
  maximum), fenced to the current canonical worktree, and routes explicit Edit /
  Open actions to the existing builder / managed viewer. Both actions recheck
  availability. Relative links after an execution-context change fail closed
  until historical source roots are available; the Atlas list remains usable.
  Missing or invalid manifests show an unavailable state, never a validated badge.
- Atlas creation is composed by the proprietary desktop shell because it crosses
  the AI and Atlas module boundaries. Atlas tab add/close controls use theme-colored
  Lucide SVGs; the add button occupies reserved corner space, and close controls
  are installed for both picker and builder tabs. Creation has a single AI entry point.
  `AtlasBuilderTab` embeds a compact
  `AgentWorkspaceView`, keeps a dedicated conversation in the active worktree's
  registry, and asks `AtlasIndex` to identify the first new valid bundle. The AI
  session backend adds the versioned KetAtlas output contract to the user's
  prompt; `AtlasTab` remains unaware of agent sessions.
  The builder keeps the preview canvas at full width and composes a right-inset
  AI Chat overlay capped at 400 px before and after the first preview. The chat
  remains a persistent sibling and is raised after preview geometry changes;
  native WebView stacking remains part of the opt-in native acceptance lane. Bundle-local
  file/directory watches debounce edits for 750 ms and reload only the existing
  preview browser, preserving its navigation state and the ongoing conversation.
  Partial JSON writes retain the last preview until the manifest is parseable.
  A prolonged physical manifest deletion enters explicit bundle recovery, while
  a present but invalid candidate shows that the last valid preview is retained.
  A persistent toolbar AI toggle hides the whole chat panel without stopping its
  agent or recreating the view. The preview then occupies the full available
  width. The toggle pulses while running and labels pending questions without
  automatically opening chat or stealing focus; Stop remains a separate action.
  The preview's stable bundle path plus selected flow ID and Builder conversation
  form the prompt context. The selected flow is a preferred focus hint, never a
  filesystem isolation or authorization boundary. As in the mock's `--screen=atlas`, the
  header names it with its screen count ("Getting started · 2 screens"). It also shows
  "Validated preview", or "Checking changes" while a manifest is mid-write. The composer
  asks "Ask for a change to <flow>…".
- The root CMake build selects the edition (ADR 0029). Pro composes its targets
  with the `FaifoCodeCM::*` targets of `core/`. Product code must not include files by reaching through
  `core/`; exported include paths and targets form the boundary.

## Agent runtime

The first provider is the installed Codex CLI in `app-server --stdio` mode. The
daemon starts it on the first prompt and keeps it alive independently of the
Desktop connection. Desktop starts the daemon as a detached process when needed,
discovers sessions by canonical worktree, and attaches after reconnect. The
daemon journal replays normalized user, assistant, item, approval, turn, and
current-window occupancy (`usage.context`) events; UI updates remain incremental.

Repository prefix and private recall accounting lives in the daemon's
`prefix_memory` component. The qualified adapter supplies effective capacity,
occupied tokens, and coverage of accepted deliveries. The caller supplies
serialized bounds for required input and reserves for ordinary replies and tools.
Accounting returns only the optional items it durably reserved. It has no
provider dispatch, user-text rewriting, model warm-up, or compact operation.

The host-owned journal binds a receipt to one verified physical window, including
its account, thread, model, and generation. Parking leaves that journal intact.
Compact invalidates older observations and retains charges until the host
reconciles what survived. Even once absence is proved, a resend has a new
attempt and an independent charge. The pre-dispatch history and permission
checks are owned by the delivery caller. It must use only opaque references in
receipts, bind a reading to its actual coverage, and initialize a fresh journal
only after verifying the new window and any carried history.

Turns use the selected read-only, workspace-write, or full-access sandbox. The
daemon's approval broker exposes user-input and approval requests to one
authoritative responder with expiry. Every provider process is a
`ProviderAdapter` (`apps/daemon/src/providers/ProviderAdapter.h`): availability,
calls, catalogs, approval replies, runtime status and capabilities. SessionHost keeps
them in one registry keyed by adapter name instead of a pointer per provider. Codex
also forwards raw app-server notifications that SessionHost projects; Claude and
Cursor translate their own streams into canonical events. Codex remains the default
provider. A Claude adapter can run beside it: the daemon supervises a Claude Agent SDK
sidecar, normalizes its stream into the same journal events, and Desktop only
selects the provider. The sidecar is packaged as FaifoCode's JavaScript in
`FaifoCode.app/Contents/Resources/claude-sidecar` (not `Contents/Helpers`; codesign treats
every file there as nested code). It does not ship a second Node: the daemon launches
`index.mjs` with the bundled `faifocode-browser` Node at
`Contents/Resources/faifocode-browser/bin/node`. Every build stages that tree with
`apps/daemon/providers/claude-sidecar/package-sidecar.mjs`, and the bundle check fails
without it. `cmake --install` copies the staged sidecar and `assets/agent-skills` after the
bundle and replaces the installed copies, so neither keeps files from the tree the bundle was
last built with (#124), as for the browser runtime (#94).

Packages carry no Claude Agent SDK and no Claude Code. FaifoEngine runs a tested pair that the
user installed (`apps/daemon/src/providers/claude`: it only reads those folders, checks their
digests before a turn and names them to the sidecar):
[Claude runs from a pair the user installs](decisions/2026-12-25-claude-user-installed-pair.md).
A development build may bundle them (`FAIFOCODE_BUNDLE_CLAUDE`).

The daemon builds agent messaging instructions and team role guidance from
fixed text. It puts conversation identity, team settings and the assignment
briefing in the first provider turn. Codex and Claude receive the shared guidance in
their instruction fields. ACP receives that guidance in a leading prompt
block because it has no system instruction field. Tool availability and
provider-generated context can still affect the provider's cache prefix.
The initial message snapshots team settings. Each role uses `team_get` when
it needs current settings. If a provider loses or replaces its history while
the daemon still has a thread ID, that turn may lack the initial identity and
team block. This can happen when ACP falls back to a new session after a
failed history load. The daemon does not currently reinsert the block in this
case.

ACP providers share `providers/acp/AcpAdapter`: it owns stdio process lifetime,
bounded JSON-RPC framing and response correlation, initialization, session
creation/loading with host-supplied MCP servers, prompt/cancel, permission
responses and canonical transcript events. CLI discovery, launch/version policy,
model catalogs and provider extensions stay in each concrete adapter. Cursor's
`cursor/*` requests and account/model error explanations remain Cursor-specific;
the shared engine has no provider names or installation paths. MCP permission
exemptions default to denied: only a concrete adapter can interpret its own
trusted tool identity. Provider-specific client capability metadata and session
mode identifiers are opt-in hooks.

ACP sends the host guidance block on the first successful prompt for each native
session and whenever the guidance changes. Loading the same history in a replacement
worker keeps the recorded guidance. Creating a new session clears its record.
Detailed browser and Mermaid workflows live in the bundled tool guide. FaifoComputer
provides its workflow through MCP instructions and tool schemas.

The daemon supplies the team role to the Claude sidecar on each turn. The
sidecar excludes redundant native tools by role. The Claude developer launch
includes frequently used tools in the initial context through role-specific
loading metadata. The MCP list shows Team tools allowed for the member's role
and planning mode. Calls continue through the daemon authorization checks.

A worktree's setup (`apps/daemon/src/setup`) is one managed job
([decision](decisions/2026-12-22-worktree-setup-on-demand.md)). The daemon reads the configuration
from the base branch and runs it only while the user's approval for that repository, computer,
place and content is in its journal database. The user starts one from the local desktop; for a
team's task the session host queues it as the assignment is sent
(`runtime/ManagedTaskSetupJobs.cpp`), and the member's own permission decides once the worktree is
no longer what its base commit holds. `session.setup.*` is not offered to agents or remote devices.

Managed background tools use the daemon registry (ADR 0127). The injected agent
MCP read credential does not authorize start/stop: those operations require a
separate, immutable per-turn capability bound to owner, generation, effective
policy and transport epoch. Reviews receive no mutation grant. Accepted jobs
retain their policy snapshot after the originating turn ends. The host revokes
old authority before setup and grants new authority only for the exact refreshed
epoch acknowledged by the adapter.

Claude waits for the owned SDK subprocess's actual exit before recreating its
query with the prior resume ID. Codex and ACP isolate managed conversations into
dedicated provider processes so one conversation's refresh never restarts another.
They confirm exit before loading the same history ID in the replacement process;
load failure cannot fall back to new history. Deleting an idle conversation also
releases only its owned transports, including prior provider handoffs, before
removing the local record. The offline adapter fixtures and installed-provider
history validation gaps are recorded in the
[refresh evidence](decisions/0127-provider-origin-refresh-evidence.md).
Cursor's installed `2026.11.11-043ef28` production-adapter probes verify completed
synthetic history, same-ID replacement, old-context exit and inventory attributed
to a fresh injected worker after load. Its implementation enables managed
mutations using the same dedicated-process barrier and exact epoch ACK. Reviews,
pending/missing ACKs and stale credentials still receive no mutation authority;
registry reads retain their separate grants. Unverified adapters remain gated.
Fixture or load-ACK success alone is not the native inventory evidence.
Copilot's installed 1.0.112 production-adapter probe verifies completed synthetic
history, same-ID replacement, MCP rotation and process exit with one authorized
Auto turn. Its implementation enables managed mutations; each actual turn still
requires successful history restoration and the exact new transport epoch ACK.

On macOS and Linux, the desktop app and the daemon extend their own `PATH` at
startup (`tool_locations::addToolDirectoriesToPath`, `modules/tools`): a process
started from the Finder or a desktop launcher gets only the system directories,
while users install provider CLIs with Homebrew or npm under a Node version
manager. Missing directories are appended after the inherited ones: the default
version's global bin of nvm (following `alias/default`) and fnm, Volta's bin and
npm's `prefix` from `~/.npmrc`, then `~/.local/bin`, `/opt/homebrew/bin` and
`/usr/local/bin`, then every other installed nvm or fnm version, newest first.
Each provider's lookup therefore finds a CLI where a terminal would, and an npm
CLI's `#!/usr/bin/env node` finds the default version's `node`. The daemon the
desktop starts inherits that `PATH`.

A Cursor adapter can run beside Codex and Claude when the user-installed
Cursor CLI is available. Discovery uses `PATH`, `FAIFOCODE_CURSOR_AGENT`,
Unix `~/.local/bin/agent`, and on native Windows
`%LOCALAPPDATA%\cursor-agent\agent.cmd` (the installer often skips PATH for
GUI processes). The daemon spawns `agent --model <id> acp` when a model other than Auto is
selected (wrapping `.cmd`/`.ps1` on
Windows), with `--trust` before `acp` for a CLI from 2026.11.11 (dialect `cursor-acp-v2`,
capability `workspaceTrust`): such a CLI refuses `session/new` in a folder not trusted in
its own terminal UI ("Workspace Trust Required"), and the daemon only starts it in a folder
the user opened in FaifoCode. It never passes `--force`/`--yolo`, so tool calls still go
through FaifoCode's approvals, speaks ACP JSON-RPC on stdio, and normalizes `session/update` and
`session/request_permission` into the same journal events. Model ids come from
`agent models`. Effort suffixes are grouped into families; the adapter maps the
selected family plus effort back to a CLI id before `--model` and
`session/set_config_option`. After `session/new` the adapter also sends
`session/set_config_option` for the selected model. A process started with
`--model` keeps that model, so a turn that switches to Auto ends the idle
process and starts it again without `--model`; the next turn loads its ACP
session again. A failed turn keeps Cursor's own words: a team or account usage
limit ("Your team has reached its usage limit … return on MM/DD/YYYY") is
reported as `limit_reached` with `resets_at` at local midnight of that day, and
a plan refusal puts the CLI-login explanation in front of Cursor's text. The CLI is never
bundled; authentication stays with `agent login` or `CURSOR_API_KEY` /
`CURSOR_AUTH_TOKEN`. The daemon does not call ACP `authenticate`. Override the
binary with `--cursor` or `FAIFOCODE_CURSOR_AGENT`.

### Provider CLI compatibility

The daemon's `providers/compat` module checks the user-installed Codex and
Cursor CLIs against `provider-compatibility.json` before each launch (ADR 0015).
It runs `--version`, caches the result by executable fingerprint, and classifies
it as `supported`, `newer`, `outdated` or `unknown`. An outdated CLI is not
started; the turn fails with the update command. Newer or unreadable versions
run and journal one `provider.runtime` notice per session. The
`provider.runtime_status` query also reports the versions of the Claude SDK and Claude
Code that run, and Settings > Providers shows the result. The supported window is
releases from the last three months, reviewed monthly.
Each provider entry also carries `readiness` (ADR 0110). It says whether the
provider can start a turn (`ready`, `missing`, `outdated`, `signed_out`, `expired`,
`key_rejected`, `limit_reached`, `runtime_missing` or `unknown`) and gives the
install, sign-in and update commands, which FaifoCode shows but never runs.
Readiness comes from the version check, quota-free sign-in probes (Codex
`account/read`, Cursor `cli-config.json`) and the states providers reported. Those
are kept in the owner-only `provider-readiness.json` beside the journal.

Features are gated on capability names, never version numbers. The manifest
maps each version range to a dialect with a baseline capability list; adapters
narrow it when ACP `initialize` reports a capability as `false` or a call is
answered with `-32601`. The daemon refuses steering without `turnSteer`, Cursor
skips `session/load` without `threadResume`, and Desktop's
`ProviderRuntimeStatus` hides `/compact` without `threadCompact` (or, for an ACP agent, its
compact command in the open conversation) and disables
Fork this conversation without `threadFork`.
Unknown Codex input is handled safely (ADR 0015 §5). `SessionHost` counts
notifications it does not act on per method and reports the counts as
`ignored_notifications` on the Codex entry of `provider.runtime_status`. A known
notification missing a required id, type or delta is skipped and journaled once
per session as `provider.protocol_error` (`provider`, `method`, `missing`).
A Codex message over the 16 MiB line limit is discarded as it streams in,
without stopping the shared app-server. A skipped notification is journaled as
`provider.protocol_error` (`provider`, `method`, `oversized_bytes`); a skipped
`turn/completed` still ends its turn, a skipped response fails only its call,
and a skipped server request is answered with a JSON-RPC error.
Unknown server requests are declined with `provider.request_declined`, and
unknown item types are journaled unchanged.
`daemon.hello` negotiates a protocol minor and returns named features
(`provider.runtime_status`, `session.fork`, `transcript.window/1`,
`transcript.large_event/1`)
while the envelope major stays 0.

## Shared browser tools

`modules/browser` resolves one host-controlled MCP launch for Codex, Claude and
Cursor and Copilot. The browser remains a separate stdio worker. Claude SDK receives the
server map per query; ACP receives it on session creation and loading. Copilot
keeps normal approvals until its structured MCP identity is verified (ADR 0120).
The same local settings control origins and enablement for all providers;
settings changes wait for the next Claude/Cursor turn. Source readiness probes
share engine selection with the worker, and built-in skill discovery uses the
bundled manifest first. See [ADR 0011](decisions/0011-browser-tools-for-all-providers.md).

The MCP worker returns local PNG paths with capture metadata. Agent guidance
allows use/copy of those original files for an authorized task before session
cleanup; filesystem permissions still come from the provider's selected mode.
This does not grant arbitrary destination writes through the browser protocol.
See [ADR 0023](decisions/0023-browser-screenshot-files.md).

Provider `imageView.path` and `imageGeneration.savedPath` files are also copied into
the daemon's bounded, owner-only media store before their item is journaled. Their
`item.result.content` carries the same image references as MCP results, so Desktop
and existing mobile media readers do not depend on a browser's temporary capture
directory. Relative paths resolve against the conversation worktree; only regular
PNG/JPEG files within the existing media byte limit are retained. Session-scoped
media authorization, fork references and capacity eviction remain unchanged.
Older path-only history still uses its original path; an already deleted original
without a retained copy cannot be recovered by this change.

### Agent browser routing

`modules/browser/BrowserAgentInstructions` owns compact host routing guidance.
Provider adapters derive it from the same captured launch used for MCP injection,
never from caller-supplied turn metadata. Codex applies it through thread developer
instructions, Claude through a system-prompt append, and Cursor through a separate
ACP context block. The user prompt, attachments and daemon journal are unchanged.
The existing large provider transports receive only a call to this shared policy;
policy text and composition live in the browser module. See ADR 0013 for limits.
The policy sends a web project with its own end-to-end setup (Playwright, Cypress,
Puppeteer or similar) to those tests first, and `faifocode_browser` covers projects
without one and what tests do not (looking at a page, special interaction,
screenshots, visual comparison). The policy allows computer use only for Safari (which the Chromium-only
`faifocode_browser` cannot drive) and for native apps that are not browsers; see
ADR 0014.

## Computer use

`apps/computer` builds `FaifoComputer.app` (Swift), a separately signed app
nested in `FaifoCode.app/Contents/Helpers`. It is the only FaifoCode process that
captures the screen or posts input, so macOS attributes Screen Recording and
Accessibility to it. It also enforces per-conversation app grants, app tiers,
the control lease and the kill switch. Input runs in the background through the
accessibility tree and keyboard events sent to one process; the real pointer is
used only on request. Granted apps move to a work display, a secondary
display by default, which screenshots show. `faifocomputer-mcp`, inside the
same bundle, is the stdio MCP front that providers launch. It forwards
`computer.v0` requests over a user-only socket. `modules/computer` owns the
opt-in settings, the host key and per-conversation tokens, the remote-turn
markers, and the routing text. Claude receives the server per query, and
Cursor receives it on session creation and loading. Codex does not receive it
yet. See [ADR 0030](decisions/0030-faifocomputer-agent-app.md) and
[ADR 0031](decisions/0031-background-computer-use.md) and
[ADR 0032](decisions/0032-computer-use-work-display.md).

## Local daemon slice

The daemon's [repository fact controls](repository-facts.md) bind enrollment to a verified Git
common directory and local owner peer. Repository evidence is parsed and approved within that
scope. The Codex turn write boundary rechecks the execution checkout, consent and native
destination. The separate local exposure record protects history reuse even when the turn has no
optional payload. Eligible facts enter only the ordinary input copy after durable reservation.
Production delivery stays in local preview until the adapter can verify the complete envelope.
Private memory shares owner enrollment and keeps separate grants.


The Pro daemon's SDD artifact reader validates a bounded Markdown subset from
immutable snapshot entries. It produces source locations, artifact dependency
status and deterministic Team deliverable descriptions. Planning acquisition,
approval and dispatch build on that boundary. See the
[SDD artifact contract](../tasks/team-sdd/artifacts.md).

The Spec Kit V2 reader accepts an explicit feature ID and a projection of one
immutable Git snapshot. It validates the project rules and the selected
feature against the [Spec Kit profile](../specs/001-team-spec-kit/contracts/profile.md).
Its source model retains stable IDs, byte ranges, deliverable dependencies and
coverage from each requirement/scenario pair to every covering task. It orders
deliverables by prerequisites and then by ID, and keeps task order within each
deliverable. An invalid snapshot yields stage status and diagnostics with no
deliverables or coverage for dispatch. Planning binds an explicit format and
feature to the round, reads the exact checked Git objects and journals per-revision
validation. Approval compares the checked manifest with the host merge commit
and records the result atomically. The detailed Planning response exposes check
history by revision. V2 Converge uses the source mapping from handoff, sealed Team
acceptance and the merge receipt. The Team journal commits the projection
with the task changes and recomputes it during recovery. The desktop reads
the approval-bound projection through owner Planning detail.

Worktree selection is provider-specific. Codex can select the next turn's cwd during
an active turn. Claude supports selection between turns, with startup, shutdown,
pending input and live background tasks fenced by the daemon. Its next SDK query
resumes the same thread in the selected cwd, after copying the newest persisted
project transcript there; returning to a former cwd must not restore stale history.
The sidecar independently rejects a cwd change while legacy native background
tasks drain. New managed jobs use the daemon registry of ADR 0127 with immutable
job cwd; the shared `faifocode_agents` MCP tools bind every provider to that API.
Claude native background/subagent entry points are disabled through the pinned
SDK settings, tool exclusions and deny hooks. The shared MCP start can return
terminal results inline within a ten-second grace. Afterward, completion uses
the daemon's durable owner-wake boundary, without keeping a provider query alive.
The existing `switch_supported` and `switch_available` fields drive both clients;
no mobile binary or hosted service contract change is required. Cursor remains unsupported.

The independent `faifoengine` executable now owns local Codex, Claude, and
Cursor adapters, normalized session events, approval arbitration, and a SQLite WAL replay
journal. Its user-restricted `QLocalSocket` protocol is defined by ADR 0002 and
tested with client disconnect/reconnect. `modules/remote` implements the Desktop
client, daemon discovery/startup, reconnect, idempotent request retry, and replay
pagination. Journal append commits mandatory delivery/replay/activity/blob writes
and the session cursor as one unit; ignored single-row writes fail the transaction
(ADR 0058). Superseded replay deltas and running activity must also satisfy their
postconditions before commit; running-turn partial indexes avoid settled-history
scans (ADR 0063). Append validates stored integer counters and the complete cursor range
before mutation; unsupported/exhausted state is preserved (ADR 0059).
Fork checks complete history copy counts and a still-unused destination in its
transaction, so a delayed provider response cannot replace another session (ADR 0060).
Fork also refuses unsupported source counter types/signs before copying metadata
(ADR 0061).
Desktop's existing presentation model is retained behind a protocol
translation facade; raw Codex JSON-RPC is not exposed over IPC.

Remote session creation is a worktree-scoped command and does not require an
existing session key. The daemon advertises only canonical worktrees retained in
its local journal, decrypts a request to its enrolled X25519 device key, resolves
the opaque repository/worktree identity back to that catalog, and passes only
the resolved existing directory to the ordinary `session.start_turn` path. Its
authoritative session ID and generation are sealed directly to the requesting
paired device; supplied filesystem paths are never accepted from the cloud.

## Principles

1. Keep startup synchronous work minimal.
2. Load heavyweight services only when a feature needs them.
3. Keep parsing, indexing, and project search away from the UI thread.
4. Prefer process-based extensions over an unstable in-process C++ plugin ABI.
5. Measure startup time, memory, and large-file behavior before adding features.
6. Keep Git optional and read-only; terminal workflows remain the source of truth
   for operations that mutate a repository.

## Suggested milestones

1. Editing foundation: robust encodings, line endings, recent files, session
   restore, and drag-and-drop.
2. Workspace: file watcher, project search powered by ripgrep, and command
   palette. The non-indexing file tree is implemented.
3. Code intelligence: Tree-sitter and optional LSP processes.
4. Extensions: versioned JSON-RPC protocol with out-of-process plugins.

The Desktop worktree picker controls the file/Source Control root independently of conversation identity and daemon execution context. Selection never sends session.worktree.switch or navigates the active conversation. The picker uses a searchable scrolling collection with incremental reads rather than page buttons. Transcript continuations publish each page independently with adjacent read-ahead; a fenced 15-second deadline clears abandoned loading state and exposes retry without replacing existing rows.


### Claude provider credentials

[ADR 0026](decisions/0026-claude-api-key.md) defines the private, host-scoped BYOK
boundary. `ClaudeCredentials` owns storage and fixed-endpoint validation;
`LocalIpcServer` routes authenticated local credential commands without SessionHost
journaling; `ClaudeAdapter` supplies settings only to its sidecar's new SDK query.
The desktop composes the native credential form in Settings → Providers.

### Shared model-backed Két UI

Explorer and Source Control render Két row recipes through Qt item delegates, retaining lazy filesystem loading, stable selection and inline rename. Explorer creates entries through an inline Két field and only writes after confirmation. Git mutations live in `GitService`: paths use the same canonical-entry normalization as diff requests, use literal Git pathspecs, serialize operations and suppress stale completion notifications after a workspace switch. Commit acts on the existing index only; it never stages files implicitly.

`terminal/TerminalTab` now owns the shared session/view lifecycle for the FaifoTerm window and the embedded multi-tab `TerminalPanel`. Closing a tab stops only that session; hiding the panel preserves sessions. A FaifoTerm tab can be split into panes, each with a `TerminalTab` of its own; the embedded panel has no panes (`core/docs/architecture.md`). The shared terminal target exports the tab implementation, so Pro does not depend on the standalone app target.

### Pro sidebar presentation

Sidebar placement is separate from mutable execution scope. Conversations retain the
repository captured by their generation's first navigation record; teams retain their
creation placement and keep member rows together when tasks use other repositories.
Known no-repository is distinct from legacy unknown placement. Local and paired display
metadata preserve this distinction without changing execution routing or authorization
([decision](decisions/2026-11-17-sidebar-origin-placement.md)).

The native sidebar composes Két SegmentedControl, GroupHeader, ConversationRow and UpdatePill controls; the standalone Agent Workspace uses their QML counterparts. Conversation selection, context actions, collapsed repositories and preview limits keep their existing session-manager routing. Repository headers and team rows draw no conversation or member count; the count stays in their accessible description. Rows draw no user tags and the sidebar has no tag filter (ADR 0117); a team member's role is in its row's hint and accessible description, not drawn, and the conversation header does not show it either. This UI does not infer a finished turn's approval intent. The `awaitingReply` projection has a distinct kit state when supplied.

The sidebar reads the local daemon's `storage.size.read` capability through the existing CodexAppServer facade. The adapter accepts only read/apply operation names and requires a ready daemon advertising the exact operation. A visible window refreshes advisory status at most once a minute, with one in-flight request, a deadline and stale-response fencing. It shows the warning only from an authoritative successful response, hides stale status on disconnect, and links to Settings. This does not change retention policy or start a provider turn.

Question and approval presentation uses the shared kit question-card recipe.
Answer IDs and pending/closed state still come from the transcript broker; the
UI preserves drafts and guards repeated submission. Completed background task
receipts can be hidden locally per conversation/task incarnation; this never
deletes daemon task history or stops a running task.

The standalone Agent Workspace sidebar also uses repository → conversation
composition. It does not render a worktree rail; the execution picker owns
checkout selection, and worktrees are created for a conversation (ADR 0111). The native shell retains
its multi-repository grouping.

The native sidebar's kit text field filters the existing repository/conversation tree in place.
It compares repository names/paths and conversation titles case-insensitively, without searching
transcripts or requesting a search API. Repository matches retain the whole group; title matches
retain their repository/team ancestors. The tree materializes matching history rows using its
existing per-group diff; unmatched hidden history stays unbuilt. Filtering changes presentation,
not projections, selection,
pins, ordering or saved folds. The query is temporary window state and survives model updates.
After visibility changes, native guide/folder/group layouts refresh from children to parents
before the list measures its content height. Hidden rows and preview footers contribute no
reserved height; extra viewport space stays outside the repository tree.
Ctrl+Alt+K (Cmd+Option+K on macOS) focuses it; Ctrl+K remains an editor chord prefix.

Global Spotlight (Ctrl+P, Cmd+P on macOS) wraps the kit CommandPalette in a transparent native popup so it
stays above the embedded QQuickView. Product filtering retains ranked name/path
matches and Atlas IDs; unavailable entries cannot activate and produce an explicit
empty-state explanation when they are the only matches. Context menus use kit
recipes and route Change worktree through the existing revisioned execution picker.

Compact conversation window (Shift+Cmd/Ctrl+M or the header icon) is desktop
presentation only: the same view, conversation and composer draft remain mounted.
It hides sidebar/details, restores prior geometry on exit and expands when opening
a file detail. This is distinct from the provider context-token compactWindow in
ADR 0021 and from Atlas Builder's restricted compactMode.

On macOS (Qt 6.9 or later) the Pro window has no title bar, as in the Qt mock:
`Qt::ExpandedClientAreaHint`, with `ui/MacTitleBar.mm` centring the window buttons in a
44-point band at the top left and putting them back whenever AppKit lays them out again.
`ui/TitleBand` is that band: the top of the sidebar, and, with the sidebar hidden, a band
over every screen but the conversation, whose header takes its place
(`AgentWorkspaceView.titleBand`). Dragging a band's or the header's empty space moves the
window; a double-click does the System Settings title bar action. The sidebar toggle sits
after the window buttons (at the top left elsewhere, and in full screen, where macOS hides
the buttons) in whichever of them shows, so it stays put; View > Hide Sidebar and ⌃⌘S do the same (`MainWindowChrome.cpp`, remembered
as `sidebar/open`). The compact window and distraction-free mode hide the sidebar without
a toggle; the compact header then starts after the window buttons.

On Windows and Linux the Pro main window is one 44-point band of the same kind, with no title bar
and no menu row. One runtime value chooses how the window draws its top (`HeaderStyle` in
`ui/OneBandHeader`): the system's title bar and menu bar, the macOS band above, or the menu
layout, which is the default on Windows, and on Linux where the window manager can move a window
without a frame. The menu layout does not depend on the platform; each platform adds its frame:

- `OneBandHeader` holds what any platform can share. The same `TitleBand` is led by a ☰ button
  and the sidebar toggle; the screen's own row (the conversation header, the content tabs beside
  Chat, or the Atlas tabs) sits in the band. The window buttons may take room at either end
  (`setButtonsRoom`, changeable while the window is open), and each row that reaches them keeps it
  clear (`updateTopBand`, `reserveTabRow`). `isDragArea` says whether a point of the band is
  empty, which moves the window, or a control; a modal's backdrop over the band moves it too
  (`addDragSurface`), and a tall dialog stops below the band. A narrow conversation header keeps
  clear of the window buttons by showing its view switch as icons and dropping pane actions from
  the right, which the menus still have. The menu bar stays on the window with no height, so
  shortcuts, Alt mnemonics, the command palette and schedules keep one source; ☰, a lone Alt and
  F10 open the same menus in a popup (`ui/AppMenu`). The band's buttons hold the keyboard only
  when Tab or a shortcut takes it there.
- `WindowsTitleBar` is the Windows frame: Qt's window flags keep the borders and shadow, and it
  draws Minimize, Maximize and Close at the top right and answers the native hit tests, for the
  top resize edge and for Maximize (`HTMAXBUTTON`, which Snap Layouts needs). The top edge
  resizes over empty band and at the corners; a control, a window button among them, takes its
  whole area. In full screen no resize border is kept off the content. The buttons are
  the app's own (`ui/CaptionButtons`, kit tokens, 46 points wide each): Qt's overlay buttons
  sit under native child views, act on press and do not repaint with the app theme. They take
  the surface of the row they end, which is a tab row's or the page's, and go under its
  backdrop while a kit dialog is open inside the window. Qt 6.11 counts such a window's side
  borders 2 px (times the rounded scale) each thinner than the client area it makes, so the
  window's width runs past the screen edge; `WindowsTitleBar` measures the difference and keeps
  it as a right contents margin, which is zero once Qt agrees with Windows.
- `LinuxTitleBar` is the Linux frame, the same on X11 and Wayland: a window without a frame
  (`Qt::FramelessWindowHint`), a one-pixel border in the kit's `border-strong`, no shadow of its
  own, and the same `CaptionButtons` at either end. Five pixels inside each edge resize the window
  (`resizeEdgesAt` in `ui/WindowFrameLayout`); as on Windows the top edge gives way to controls,
  and over a scroll bar only the 2 pixels beside its handle resize.
  They are caught at the native windows, before widgets and QML, because the chat views that
  reach the edges are windows of their own. Moving and resizing go to the window manager
  through `LinuxMoveResize`: on X11 `QWindow::startSystemMove` and `startSystemResize` start from
  the last pointer position of the window itself, which is out of date when a native child took
  the press, so it sends `_NET_WM_MOVERESIZE` with the pointer's own. The
  release then goes to the window manager, so the view is sent one of its own; without it the
  chat header takes the next click for part of the drag. Qt has no `raise()` for a
  child window on Wayland, where the one shown last is on top, so the buttons and the border are
  shown again after a native view arrives. `LinuxButtonSettings` says where the buttons go and
  which are shown, and follows changes while the app runs: `kwinrc` on KDE, the settings portal's
  `button-layout` on GNOME. Other desktops get all three at the right. The buttons are drawn
  quieter while the window is inactive. An X11 window manager that does not list
  `_NET_WM_MOVERESIZE`, or a display without one, leaves the system's title bar and the menu bar;
  this is settled once, when the first window opens. `FAIFOCODE_SYSTEM_TITLE_BAR=1` in the
  environment asks for the same, for a desktop where the frame does not work; on Wayland every
  compositor is taken to move and resize a window. The band has no window menu of its own on a
  right click; the desktop's shortcut for it still works.

Full screen hides the window buttons and takes their room back. The compact window and
distraction-free mode keep ☰ and drop the sidebar toggle. The Lite app, terminal windows and
dialogs keep their own title bars.

Off macOS, View > Hide Sidebar is Ctrl+Alt+B: the macOS chord would read as Win+Ctrl+S, which
Windows keeps for itself. The toggle's tooltip names the keys it is bound to, in the menu layout
and under the system's title bar; the macOS band's names none.

The sidebar's band ends with the Attention bell (`sidebarAttention`). The bell opens the page of
what waits for the user ([2026-12-22](decisions/2026-12-22-desktop-attention.md)) and counts it
beside its icon, in a chip filled with the accent: no number at zero, "99+" from 100; its tooltip
and accessible description keep the real number.

The account's row at the bottom ends with the Connections button (`sidebarConnections`), beside
the account and outside what opens its menu, signed in or not. It is lit while the Connections
page is open, however that was opened; under the Attention page the bell is lit instead. A click
on the lit button goes back to what Connections was opened over: the Agent Workspace, Atlas, the
files with Source Control, Search and the terminal as they were, a team's page or the Attention
page (`MainWindow::closeConnections`). Where that is gone, the Agent Workspace shows. Picking a
conversation or a team leaves Connections as well. View > Connections turned off still goes to
the files.

Files and changes open from View > Explorer, Focus Explorer and Git > Source Control. The
persisted width (`sidebar/width`, 180 by default) shows 15% narrower (153) while the window is
under 1600 points wide, and never so narrow that the bell at its widest runs under the toggle,
or the FaifoCode logo is squeezed
(`ActivityBar`); a long account name is elided. A saved width narrower than that shows at what is
needed, and a drag starts from the shown width and stops there.

Each conversation opens as Chat, Editor or Git, as in the mock's `WorkspaceScreen`
(`MainWindowConversationViews.cpp`). A Git | Editor | Chat switch (the kit's
`FaifoSegmentedControl` with icons) leads the conversation header at `contentStart`, so the
inset for the window buttons and the sidebar toggle still applies and switching views never
moves it; View > Git View, Editor View and Chat View do the same. Chat keeps the transcript on
the left of `workspaceSplit_` and the content pane beside it. Editor shows the explorer, the
content tabs (the agent detail pane) and the conversation in a column on the right; Git shows
the worktree's changes (`GitChangesPanel`), the content tabs with the selected change's diff,
and the conversation. Both put the header across the window: `AgentWorkspaceView` hands the
shell a second `QQuickView` on the same QML engine (`createHeaderBar`, the same `agentHost`)
under the title band, and the header above the transcript hides while
`AgentWorkspaceView.conversationView` is not `chat`. That bar is only as tall as the header, so
its menus and tooltips open as `Popup.Window`. The view is kept per conversation (worktree path
and conversation id) for the session; a new conversation keeps its view when it is numbered.
The compact window and a remote machine's workspace always show Chat. A file from the
explorer, Quick search or Source Control opens in the Editor view, Open file in Git goes there
too, and Git > Source Control and the Changes tab's Open Source Control open the Git view (a
folder without Git keeps the Source Control screen). Column widths come from
`ConversationViewLayout`: below a 1600-point window the explorer or change list is 211 points,
15% narrower; from 1600 it keeps 248 and the conversation beside Editor and Git takes 32% of
the workspace, from 384 to 576 points. The content keeps at least 280 points: a narrow window
drops the explorer first, then narrows the conversation to 240. The sidebar narrows at the same
breakpoint (above). Widths the user drags the explorer or change list and the conversation to
replace these defaults for the window (in points, so they follow the zoom), shared by Editor and
Git: opening or switching files, switching conversations and resizing keep them, and a window too
narrow for them narrows the conversation before it drops the explorer.

Pull requests opens one reusable tab for the selected conversation. A team's
Pull requests button opens the same list beside its board, with task IDs.
The local desktop reads `pull_requests.get` for a team ID or the selected
conversation's Engine session ID, and refreshes its snapshot on
`pull_requests.changed`. The Engine projects verified GitHub monitor facts for
recorded team links. The full reads keep their own refresh interval so a
monitor update can refresh one PR while other rows are still due. They run on
their own worker, not behind the team monitor's queue. A team's full read asks
GitHub once per repository through `gh api graphql` (up to 50 PRs per request,
state, head, branches and check rollup) and reads only what that answer leaves
out one PR at a time, starting with the PRs the current snapshot lacks so a read
cut short by its time budget does not starve the same ones. Team rows read this
way take CI from the check rollup only. The team monitor reads the same way, with the
workflow runs of the PRs that match a task
([ADR 0118](decisions/0118-team-tasks-done-by-pull-request.md)). For a
conversation the Engine performs a bounded lookup of its checkout's
GitHub origin, branch and exact head, then reads those PRs in one request too.
When the host's GitHub CLI is why nothing could be read, the snapshot's `reason` is `gh_missing` or `gh_signed_out` (sign-in is told
apart for a conversation only); the CLI's own output is not sent. The snapshot identifies a PR by its
repository, number and head and carries independent pull request and CI
states. Active workflow runs verified for that repository, pull request number
and head take priority in the CI badge. When those runs finish, unsuccessful
conclusions show as failed even if the check rollup still reports a pass. The
badge uses the rollup when GitHub reports no matching workflow run. The desktop
marks paused updates and discards responses that arrive after the user changes scope. Work report
is available in Open content and from its transcript card. A row also carries `review`
(`approved`, `changes_requested` or empty), `conflict` and `comment_times` (UTC, oldest first) when
GitHub's answer had them; a missing field means it is not known, and a reader keeps what it knew of
the same commit. `read_at` is when GitHub was asked,
in ms. A snapshot whose last read lacks those facts for any row is `stale`; an open pull request
whose conflict GitHub has not worked out yet is one. `checks_verified` then says that every state
and check was read, and the list shows no pause. A PR the team monitor had to read by
itself comes with its checks alone, so it makes a snapshot `current` only when an earlier read got
those facts of the same commit. A monitor answer older than the row a snapshot has is not used, so
it does not make a `stale` one `current`.
A pull request that one read could not get keeps its row while it is still linked. `unanswered` names the linked ones (`repository`,
`number`) that a `stale` snapshot has no row of, and `head_commit` is the commit a conversation's
checkout is at; a row that is neither shown nor named, or is of another commit, is gone.

`apps/desktop/src/attention` lists what waits for the user
([2026-12-22](decisions/2026-12-22-desktop-attention.md)). `AttentionModel` projects one machine's
sidebar rows, team documents, failed jobs and pull request snapshots into one entry a
conversation. `Board`, one for the app, keeps each machine's last verified entries, whichever
window reported them, and hands an entry to a window that shows its machine.
`PullRequestTracker` asks the local Engine for the bounded set of teams and checkouts the model
names. `MainWindowAttention.cpp` reports the window's rows, shows the page and opens entries through
the window's existing navigation. Nothing in it answers, retries or writes.

Worktree and Connections presentation consumes kit buttons, inputs/selects,
status badges and palette/profile values. The execution picker retains its
paginated QListWidget model and paints visible rows from treeItemRecipe; search,
revision fencing and acknowledgment-driven context changes retain their existing
ownership. Pairing confirmation and changed-claim rejection remain daemon-backed.

## App-wide toast and embedded input placement

Agent Workspace maps its QML composer's upper edge through the embedded view into
window coordinates and registers the reserved bottom height with the kit's generic
Toast API. Composer and ancestor geometry/visibility notifications refresh the
reservation; reparenting refreshes the watched widget ancestors and releases the
old window only when this workspace owns its reservation. Hiding the workspace or
its composer clears the owned reservation, and teardown disables geometry callbacks
before unloading QML. The mock and workspace-local QML toast map the composer into
the toast parent's coordinate space for the equivalent Quick reservation. This changes overlay placement only, not transcript/input layout.

Machine Workspace registers its own QWidget composer using the same toast ownership
property. Its transcript-only Agent Workspace cannot clear the Machine reservation.
Composer growth, visibility, ancestor movement and reparenting refresh the measured
window-space top; teardown and hide clear only a reservation held by that view.

### Color-scheme publication

ThemeManager delegates canonical selection and snapshot preparation to
`ThemeSchemeController` in `core/src/ui/theme/`. A revisioned selection store owns
committed process-wide preferences; temporary previews never write it. User
schemes are prepared on Qt Concurrent workers and generation-checked before one
GUI-thread publication through faifo-qt runtime color overrides. Consumers retain
their existing documents and terminal sessions. See `color-schemes.md` for the
current API and integration limits.
