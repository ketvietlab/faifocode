# FaifoCode architecture

## Boundaries

```text
Qt application shell
    -> editor adapter
        -> Scintilla + Lexilla
        -> native persistent typography settings
    -> document core
    -> workspace explorer
        -> QFileSystemModel (lazy directory loading, no content index)
    -> Git service
        -> system Git CLI via short-lived asynchronous processes
    -> terminal panel (lazy)
        -> terminal UI (Qt Widgets selection, search, painting)
        -> terminal core (Qt Core + libvterm, no Qt Widgets)
            -> VT state and bounded scrollback
            -> PTY process backend
                -> forkpty (macOS/Linux)
                -> ConPTY (future Windows backend)
    -> FaifoTerm macOS terminal shell
        -> native windows and menus
        -> one terminal UI/core session per open tab
    -> reusable settings shell
        -> public appearance settings and built-in theme selection
        -> consumer-owned pages through a narrow extension contract
```

- `src/app` owns windows, menus, tabs, and user interaction.
- `src/editor` adapts Scintilla to FaifoCode concepts. Scintilla API calls must not
  leak into the application shell. Editor typography is normalized and persisted
  here, then shared with read-only diff views.
- `src/core` owns documents and persistence. It must not depend on Qt Widgets.
- `src/workspace` owns the lightweight file tree and filesystem actions. It
  discovers entries only when folders are expanded and does not build an index.
- `src/git` owns read-only repository discovery, status/diff requests, porcelain
  parsing, and linked-worktree discovery. It never stages, commits, or changes
  the checkout.
- `src/terminal` is split into `FaifoCodeCM::terminal_core` and
  `FaifoCodeCM::terminal_ui`. `TerminalSession` owns VT state, bounded scrollback,
  keyboard encoding and `PtyProcess` without depending on Qt Widgets;
  `TerminalView` and `TerminalPanel` own painting, selection, clipboard, search,
  and panel actions. `TerminalView` keeps each behaviour in its own file:
  `TerminalViewPainting`, `TerminalViewInput` (keyboard and input methods),
  `TerminalViewSelection` (with the clipboard and mouse), `TerminalViewSearch`,
  `TerminalViewMarks`, `TerminalViewCommands` and `TerminalViewContextMenu`;
  `TerminalView.cpp` has setup, theme and geometry. Links are outside the view:
  `TerminalLinkFinder` reads one line of the session, `TerminalLinkText` finds the
  names in it and `TerminalLinkPolicy` decides what may open (all in
  `terminal_core`), while `TerminalLinkPointer` handles the pointer, underline, card
  and click, and `TerminalLinkOpener` hands a target to the system.
  `FaifoCodeCM::terminal` remains a compatibility target for the complete UI.
  `TerminalSession` gives each line an id that keeps naming the same text: `lineAt`
  and `rowOfLine` convert, and `linesMoved` reports a reflow
  after a resize, inserted or deleted lines and an erased screen. `TerminalMarks`
  holds the marks and bookmarks on those ids; `toJson` and `restore` save them
  with a tab's text, and each mark records whether the user, a Return at a prompt
  or a command placed it. `PtyProcess` isolates platform process creation so a
  ConPTY backend can be added without changing the session or UI contracts. Its
  PTY master is marked close-on-exec right after `forkpty`, so shells and child
  processes started later do not inherit another terminal's master. A process
  forked by another thread in the short window before that is not covered.
  Stopping sends the shell SIGHUP. A shell that has not exited yet is then
  reaped by a shared reaper thread, and killed after 2 s if it ignores the
  hangup. At application exit the reaper is joined once its shells are gone, so
  quitting right after closing a terminal leaves no stray shell behind.
  `ShellIntegration` starts zsh, bash and fish with a script that marks prompts, commands
  and the directory; `TerminalSession` turns the marks into `commands()` and
  `currentDirectory()` (see `docs/architecture.md`). `TerminalViewCommands` shows
  those commands as blocks and copies, selects or places them again. A host adds its
  own items with `TerminalPanel::setCommandActions` or `TerminalView::setCommandActions`;
  each receives a `TerminalCommandBlock` when the user chooses it.
  `src/terminal/notice` marks tabs and panes whose command ended or whose bell rang out of
  sight: `TerminalAttention` follows the panes of one tab strip through hooks, so a window with split panes and the embedded panel share it, and
  `CommandNotice` makes the bounded text. `DesktopNotifier` is the interface to the system's
  notifications; the application installs `MacDesktopNotifier` (FaifoTerm) or `FreedesktopNotifier`
  (`src/app`, FaifoText on Linux), and no library links a notification framework
  ([decision](../../docs/decisions/2026-12-23-terminal-command-notices.md)).
- `src/terminal_app` is the macOS-only standalone application shell. It owns
  windows, tabs, native menu actions, the profile Settings window, Finder open
  requests, and LaunchServices metadata, while reusing `terminal_core` and
  `terminal_ui` unchanged. `TerminalProfile` and `TerminalProfileStore` live in
  `terminal_core` without colors or fonts of their own types; `TerminalTab`
  takes the profile's launch options and scrollback, and the window draws its
  colors and text because both also depend on the app
  ([settings](settings.md#faifoterm-profiles)). A tab's page is a
  `TerminalPaneArea` (`src/terminal_app/panes`), which lays out one `TerminalTab`
  per pane after a `TerminalPaneTree`. The tree has no widgets: it holds the splits
  with their shares, each pane's folder and profile, and the focused and zoomed
  pane, and reads and writes itself as versioned JSON, so a saved layout is the
  tree alone. A pane hidden by a zoom keeps its size and its shell but does not
  paint. `TerminalWindow::currentTab()` is the one way to the session the menus and
  tools act on, the focused pane, and `currentTabChanged()` reports another one.
  `terminalTitle()` in `terminal_core` composes a title from its settings, the
  program's title and the running command. The settings belong to the tab:
  `TerminalPaneArea` keeps them and gives them to each of its panes, also to one
  split later. The Inspector (`src/terminal_app/inspector`) finds what it shows only
  through `currentTab()`, `currentPanes()` and `currentTabChanged()`, and reaches
  processes only through `TerminalProcessSystem`: tests replace it, and
  `signalTerminalProcess()` is the one path that sends a signal, after reading the
  pane's terminal again.
  Window groups are in `src/terminal_app/groups`. `TerminalWindows` opens every window, from
  a group or not, and gives it the same `SecureKeyboardEntry` and Window menu.
  `TerminalWindowLayout` is the saved form of the windows and places them on the screens it
  is given; it has no widgets, and `WindowGroupStore` is the only code that reads and writes
  the groups' file ([format](../../docs/decisions/2026-12-23-terminal-window-layout-format.md)).
  Resume is in `src/terminal_app/resume`. `TerminalResume` decides when windows and text are
  saved, restored and deleted; `ResumeFiles` is the only code that touches their files, and
  `TerminalSession::savedText()` and `restoreText()` turn a terminal into text and back
  ([storage](../../docs/decisions/2026-12-23-terminal-resume-storage.md)).
  `SecureKeyboardEntry` is the only code that calls secure event input: it
  holds it while the user's choice is on and a terminal window is active, whichever
  pane has the focus, and releases it on every other transition and at quit. The
  target is enabled by default for public macOS app builds and stays out of
  embedded consumers whenever `FAIFOCODE_CM_BUILD_APP=OFF`.
- `src/preview` keeps Mermaid output as SVG through the full-size diagram viewer;
  mouse-wheel and native trackpad pinch gestures zoom the vector scene without
  rasterizing it.
- Proprietary FaifoCode features consume a pinned FaifoCode revision and live in
  separate files and targets. They must not be added behind compile flags in
  this repository or implemented by modifying CM files without publishing those
  modifications under MPL 2.0.
- Reusable CMake targets are exposed through the `FaifoCodeCM::` namespace. The
  public app is optional through `FAIFOCODE_CM_BUILD_APP`, so a proprietary
  consumer does not compile or package the CM shell.
- `develop` is the integration branch. Production consumers pin a commit from
  `main`, preferably the commit identified by an immutable `cm-v*` release tag.
- Terminal creation is lazy. Hiding its panel only detaches the visible area; it
  does not stop the shell. The first implementation retains one session, while
  the planned session registry will retain one or more sessions per worktree.
- `src/app/SettingsDialog` owns the reusable tabbed settings shell. Public
  appearance values are applied as one normalized snapshot; proprietary
  consumers register self-owned pages through `SettingsHost`, with validated
  stable identity, deterministic ordering and ownership transfer only after a
  successful registration. Their storage and behavior remain outside CM. See
  `settings.md`.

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

## Document display modes

Markdown documents open in an embedded preview with a horizontally centered floating Preview/Source control, 100 px above the document viewport bottom. The Scintilla source buffer, undo history and cursor remain alive across switches. Preview parsing is cached by content, path, theme and typography; hidden documents defer refresh until shown. Body width is capped at 960 logical pixels. Large-file mode retains source-only behavior.

GitDiffView defaults to Diff and adds Preview/Source for Markdown. Preview and read-only Source show the right-hand revision: the index for staged changes, the working tree otherwise. Git revision reads are generation-fenced; failed index reads never fall back to unstaged content. MarkdownModeController owns presentation without changing EditorWidget identity or duplicating private product code.

## Reopening files changed outside the editor

`EditorWidget::refreshFromDisk()` reads a clean open file again on explicit reopen.
It compares decoded content rather than size/mtime, preserves caret/selection and
scroll, and keeps undo/redo when bytes are unchanged. Dirty buffers are never
replaced. A missing/unreadable file returns an error without replacing the current
buffer. Hibernated documents use their normal restore path. Markdown retains its
Preview/Source mode and invalidates the rendered content when text changes.
Consumers call this exported API when activating an already open file.
