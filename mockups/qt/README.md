# FaifoCode Pro · Qt mock

The interactive design reference for FaifoCode Pro, built with the
[Faifo Qt kit](https://github.com/ketvietlab/faifo-qt) (`Faifo` QML module). It
replaces `faifocode.ketatlas` ([ADR 0033](../../docs/decisions/0033-qt-design-mock.md)).
Every value comes from deterministic fixtures in `qml/Fixtures.qml`; nothing
talks to the daemon, Git, a provider or the network.

## Build and run

Qt 6.8 or later with Core, Gui, Qml, Quick, QuickControls2, Svg, Test and
Widgets, and LinguistTools (`lrelease`). Tests are enabled by default
(`BUILD_TESTING=ON`) and also require Python 3 and
Qt's `qmltestrunner`, including its QtTest QML module. Install the Qt Quick Test
tools with the SDK, or set `FAIFOCODE_MOCK_QMLTESTRUNNER` to the matching runner
executable if it is not in the SDK bin directory or `PATH`.

```sh
cmake -S mockups/qt -B build/mock -G Ninja -DCMAKE_PREFIX_PATH="$(brew --prefix qt)"
cmake --build build/mock
build/mock/FaifoCodeMock.app/Contents/MacOS/FaifoCodeMock      # macOS
```

Run the deterministic model, team-language and screen smoke checks offscreen:

```sh
QT_QPA_PLATFORM=offscreen ctest --test-dir build/mock --output-on-failure
```

For an interactive-only build without `qmltestrunner`, disable test registration
in a separate build directory:

```sh
cmake -S mockups/qt -B build/mock-interactive -G Ninja \
  -DCMAKE_PREFIX_PATH="$(brew --prefix qt)" -DBUILD_TESTING=OFF
cmake --build build/mock-interactive
```

The kit is pinned by commit in `CMakeLists.txt`. Use a local checkout with
`-DFETCHCONTENT_SOURCE_DIR_FAIFOQT=<path to faifo-qt>`, and offline copies of the
Porto Faifo archives with `-DFAIFOCODE_MOCK_PORTO_FAIFO_SANS_ARCHIVE=<path>/PFSans-1.3.0.zip`
and `-DFAIFOCODE_MOCK_PORTO_FAIFO_MONO_ARCHIVE=<path>/PFMono-1.3.0.zip`.

## Product screenshot scenes

### Agent Chrome window

Use `--screen=settings` with `--state=browser-window-off`, `browser-window-on`,
or `browser-window-unavailable` for the three **Settings → Browser** review states.
The last keeps the saved preference visible and explains the headless fallback.

Use `--screen=workspace --state=browser-windowed` for the transcript after the
user opened the page-only tab with **Show Browser**. **Show Chrome** raises a
separate Qt window that stands in for Chrome, with the same Cinder Trail page and
agent pointer. Closing it closes the fixture pages. Use `--state=browser-chrome`
to capture that separate window directly.
The mock uses a fixed page fixture and illustrates window placement and pointer
appearance. Chrome focus, native page input and capture isolation are worker checks.

Capture each scene with `--light` and `--dark`. Use `--size=1024x640` for the
narrow Settings and transcript checks and `--size=1440x900` for the wide review.
The standalone Chrome fixture starts at 1000 × 660 logical pixels.
See the [light and dark captures](evidence/chrome-window/README.md).

### Pull requests

Use `--screen=workspace --state=pull-requests-all` for the Agent Workspace
with all of its fixture PRs visible. `pull-requests` opens the Open filter,
`pull-requests-empty` opens a conversation with no linked PRs, and
`pull-requests-paused` shows the last known checks for a conversation with
interrupted updates. Retry simulates the next CI result. Select a conversation
in the sidebar to see its own PRs. Use `--screen=teams --state=pull-requests`
for PRs identified by team task.

The toolbar dot indicates an open PR in the selected scope, including drafts.
Open on GitHub sits at the right of each row and previews the destination for
the fictional repository. In a narrow pane, the right-aligned arrow retains
the action label as its tooltip and accessible name. **View diff** opens what the request
changes, beside its Developer's conversation (see "Review and worktree flows"). Use
`--size=1024x640 --zoom=1.25` to review title wrapping.
Run the toolbar, tab, filter, scope, retry and Work report checks in both themes:

```sh
QT_QPA_PLATFORM=offscreen ctest --test-dir build/mock \
  -R '^mock_pull_requests_' --output-on-failure
```

### Inline conversation decision

Use `--screen=workspace --state=decision` for a synthetic request to merge
two pull requests. The card follows the agent's question. Each action sends
one simulated owner reply, while the composer accepts a different answer.
Focus alone never submits. The fixture has no daemon, provider or Git access.

Use `decision-long` to check wrapping, `decision-pending` to inspect locked
actions, and `decision-error` to try again. `decision-answered`,
`decision-declined` and `decision-custom` display the actual fixture reply.
`decision-expired` leaves the old request visible but disables its actions.
Record the checkout SHA along with each capture, and use the same size, theme
and zoom when comparing against production. Omit `--light` and `--dark` for
Follow System.

Cinder Trail is a fictional field journal. These scenes follow the 1.4 release:
the trail picker is implemented, the Linux offline check needs a dataset choice,
and the first offline field note is mapped in an Atlas. Conversations, people,
routes and machines in the captions are fixture data.

From the repository root on macOS, capture at 1440 × 900 logical pixels and 2×
scale. Qt writes a 2880 × 1800 PNG. Use `--dark` for the dark variant.

```sh
mock=build/mock/FaifoCodeMock.app/Contents/MacOS/FaifoCodeMock
QT_QPA_PLATFORM=offscreen QT_SCALE_FACTOR=2 "$mock" \
  --size=1440x900 --zoom=1 --light --screen=workspace --state=report-details \
  --screenshot=workspace-report-details-light@2x.png
```

Use the screen arguments below with the same size, zoom, scale and theme.
The Teams board opens in English. Schedules captures its own window at the
requested size.

| Scene | Screen arguments | Use |
|---|---|---|
| Work report and diff | `--screen=workspace --state=report-details` | **Agent said done, work isn't**. Completed work, a blocked Linux check, changed files, a diff and the dataset question. |
| Workspace changes | `--screen=workspace --state=details` | Review the picker update alongside its changed files. |
| Running turn | `--screen=workspace --state=running` | Follow startup profiling and its background tasks. |
| Pending question | `--screen=workspace --state=question` | Show where the onboarding review pauses for input. |
| Team board | `--screen=teams --state=board` | **Agent Manager**. Codex leads, Cursor develops and Claude reviews. The board shows criteria totals, a review verdict and a pending decision. |
| Atlas map | `--screen=atlas` | **Atlas development way**. Show the three-step offline flow, interactive screen previews and AI Chat. Add `--state=sync` to capture the follow-up flow. |
| Atlas Builder conversation | `--screen=workspace --state=atlas` | **Atlas development way**. Show the original prompt and the resulting Atlas. |
| Editor with terminal | `--screen=editor --state=terminal` | See the picker implementation and its test output. |
| Markdown preview | `--screen=editor --state=markdown` | Read the 1.4 release checklist. |
| Source Control | `--screen=changes` | Show the picker diff with staged and unstaged changes. |
| Schedules | `--screen=schedules` | Show the morning release brief and its run history. |
| Connections | `--screen=connections --state=devices` | Show paired devices and recent actions. |
| Linux machines | `--screen=connections --state=machines` | Show the trusted SSH and Relay hosts. |
| Computer use | `--screen=settings --state=computer` | Show display, permission and blocked-app controls. |

## Installing an agent

The self-install card above the composer and in Settings → Providers. The user installs each
agent with its vendor's command; FaifoCode types it into a terminal and never presses Return.
Fixtures are in `qml/agents/AgentInstalls.js`; nothing is run and terms links only show a toast.

- `--screen=workspace --state=install-<state>`: `none` (no agent yet), `install`, `waiting`
  (typed, waiting for Return), `detected` (installed, sign in next), `notfound`, `outdated`,
  `newer`, `damaged` (install unfinished or files changed; Claude, repaired with `npm ci`),
  `node` (Node.js missing) and `ready`.
- `--screen=settings --state=install-<state>`: the same states except `none`, in Providers.

An agent already signed in skips the sign-in step and goes straight to `ready`. On a short window
the card's text and command scroll; its buttons, the composer and the row under it stay in view.
The Claude commands carry an example macOS home. On Windows they start with `npm.cmd` and quote
the folder with double quotes.

Type in Terminal on the `install` card walks to the waiting state. Captures in light and dark:
[evidence/agent-install](evidence/agent-install/).

## Evidence

```sh
FaifoCodeMock --smoke                                    # every screen and the teams checks, fails on QML warnings
FaifoCodeMock --edition=lite --smoke                     # the same for FaifoCode, and every Search result
FaifoCodeMock --edition=lite --smoke --keys              # also chooses View > Search in Files by keyboard
FaifoCodeMock --smoke --display=secondary                # on another display, leaving the main one free
FaifoCodeMock --edition=lite --chrome=windows --screen=search --screenshot=search.png
FaifoCodeMock --screen=workspace --state=running --dark --zoom=1.25 --screenshot=out.png
FaifoCodeMock --screen=teams --open=new-team --size=1024x640 --zoom=1.25 --screenshot=out.png
FaifoCodeMock --screen=teams --state=vi --screenshot=teams-vi.png
FaifoCodeMock --screen=teams --state=vi-paused --screenshot=teams-budget-vi.png
FaifoCodeMock --screen=workspace --open=model --screenshot=model.png  # model, mode, limits (limits-cost opens Cost details, limits-api-key has none), reviewer, composer (focused) images (the image viewer), mermaid (diagrams instead of their source) toast (the app-wide toast, on any screen), or rename and delete (the conversation dialogs, on any screen)
```

Teams default to English; prefix a team state with `vi-` (or use `vi` for the
default state) for Vietnamese. Changing Language in the team menu updates the
page, board, decisions and their team controls live. The mock compiles the product's
`faifocode_teams_vi.ts` catalog directly; only additional mock copy lives in
`translations/mock_teams_vi.ts`. Provider/model names and authored fixture
content stay as supplied. `--smoke` checks the rendered English/Vietnamese
bindings and switching back; `--screen=teams --state=vi --check-state` runs the
focused check. Run only the affected checks with:

```sh
QT_QPA_PLATFORM=offscreen ctest --test-dir build/mock \
  -R 'mock_(team_copy_catalog|team_language|smoke)$' --output-on-failure
```

Screens and states (`--screen` / `--state`):

| Screen | States | Covers |
|---|---|---|
| `workspace` | `welcome`, `running`, `question`, `error`, `atlas`, `details`, `report`, `report-running`, `report-details`, `compact` | Agent Workspace: 44 px header, transcript activity, gallery, agent messages, changed files, question card, Atlas result, provider error, background tasks, composer (card, then attach, Mode menu, Model & context dialog and the Context & limits ring below it), work report at the end of a turn (counted by the app from the agent's items; live activity while running), right pane with closable document tabs (changes, Atlas, terminal, file, plan and the work report; `report-details` opens the Report tab, also in the pane's Open content menu) |
| `workspace` | `editor` | The conversation's Editor view (the Git \| Editor \| Chat switch that leads its header): the explorer on the left, the content tabs in the middle, the transcript and composer on the right, as Edit an Atlas places its AI Chat. Each conversation keeps its own view; a file from the explorer, Quick search or Source Control opens here. A narrow window drops the explorer first; the compact window always shows Chat. Below 1600 points wide the sidebar (204) and the explorer or change list (211) are 15% narrower; from 1600 they keep 240 and 248 and the conversation is 20% wider (up to 480) |
| `workspace` | `git` | The conversation's Git view: changes and staged changes with the selected file's diff in the middle, the conversation on the right. Open file goes to the Editor view; the Changes tab's Open Source Control and Git › Source Control come here |
| `editor` | | Files & Editor: explorer, tabs, breadcrumb, code, status bars. No sidebar entry: files open in a conversation's Editor view, and this screen stays for its captures |
| `editor` | `terminal` | The terminal below the editor, drawn like `mockups/terminal`, with fixture output |
| `editor` | `markdown`, `markdown-source`, `samples` | `docs/release-checklist.md` in Preview or Source, with the floating Preview/Source switch 100 px above the bottom; `samples` opens `design-system.md` with QML, C++, shell and JSON code blocks in syntax colours |
| `changes` | | Source Control: changes, staged changes, diff. No sidebar entry: a conversation's Git view shows it, and this screen stays for its captures |
| `teams` | `board`, `task`, `large`, `two-reviewers`, `empty`, `ready`, `paused`, `live`, `live-task`, `goal-open`, `disk-low`, `disk-stop` | Concept: a team's page (see Teams). `board` focuses the Cinder Trail release team on its review verdict and pending decision. `live` is a team as its members write it (choices that are sentences, a long Markdown task description, long lanes and paths, an update that is a paragraph) and `live-task` opens its first task; the page and the dialog must stay inside their width with it. `task` opens a task, `large` adds a fourth developer, `two-reviewers` has a second reviewer reviewing another task, `empty` has no team, `ready` has the user merge and T-1 Ready to merge with "Merge T-1 into release/1.4?" waiting, `paused` has used its automatic turns (banner with Resume, and the daemon's Continue? decision with the team's own budget; the header shows the turns used of it). `--open=new-team-goal` shows New team with a long goal, a drawn mention and the picker open on the next one, `new-team-unknown` a mention no conversation has; the `goal-open` state opens the team page's folded goal. `--open=new-team` (with Permissions: what the leader and the developers may do without asking, Workspace unless chosen; the reviewer stays read-only; and Automatic turns, filled from Settings › Teams), `turn-budget` (the team's own automatic turns, changed while it runs), `team-agent`, `reviewer-agent`, `team-created`, `add-member`, `add-reviewer`, `member-agent`, `remove-member`, `delete-team`, `task` or `handover` opens that dialog, and `repo-menu`, `team-menu` or `row-menu` a sidebar menu, `drag-member` a conversation held over a team's folder; `--scroll=1` starts at Members and Updates. `disk-low` and `disk-stop` show the disk warning under 20 GB and under 12 GB free (it names the free space; nothing is paused or removed), and the page lists the done tasks whose worktree is still on disk with path, size and Remove…; `--open=remove-worktree` is its confirmation, `remove-worktree-refused` the daemon's refusal in words, `remove-worktree-note` a removal after which a conversation could not be moved out of the folder |
| `connections` | `devices`, `machines`, `no-activity` | `devices` focuses on paired devices and their activity. `machines` focuses on trusted Linux hosts. The default shows This Mac, phones, activity from paired devices (the daemon's remote command audit, #86: done and refused requests, a sender that did not verify) or its empty state, Linux machines (SSH or Relay), pairing dialogs, account. `--open=activity` shows all activity, `--open=device` one phone's details, `--open=device-focus` the same with a truncated row focused from the keyboard; `--open=linux` the Connect a Linux machine dialog (SSH), `--open=linux-hostkey` its first-use host key, `--open=linux-relay` its Relay pairing, `--open=linux-details` a machine's Details |
| `connections` | `signed-out`, `expired`, `sign-in` | Signed out: the introduction (this Mac and FaifoCode App, the three pairing steps), the expired-login banner, the browser sign-in dialog |
| `settings` | `typography`, `account`, `teams`, `browser`, `computer`, `providers`, `archived`, `storage`, `updates` | The app's order: Appearance (live theme, follow system, zoom), typography, account, Agent models (opens the model picker), teams (automatic turns per team: what a new team's budget starts from), browser, computer use, providers (CLI status, Claude API access, organization usage), archive, storage (journal size by part, retention, size limit and warning, largest conversations, Compact now), updates |
| `workspace` | `job-running`, `job-queued`, `job-attention`, `job-woke` | ADR 0127 §7a: @agent/8213 ended its turn on a managed job it still owns. Its sidebar row (the kit's WaitingOnTask, or TaskNeedsAttention for unverified cleanup) and the turn's last line say what it waits on, and the task bar stays up with the job; `job-queued` names the held slots, `job-attention` waits for the user, `job-woke` is the turn the job's end started. A tap on the job's task bar row, or the turn's Show job, opens its details under the task bar (command, state, timeout, cleanup, who it wakes, latest output and the state's actions; `--open=job` starts with them open). The kit's task row has no open action yet, so the mock opens the details on a tap; the app opens the task's output pane, which lists the same facts |
| `workspace` | `claude`, `codex`, `cursor` | One transcript per provider with every content type its journal produces (see Transcript content types); the composer follows the conversation's provider and model. `--scroll=0.5` starts the transcript part of the way down |
| `workspace` | `plan-ready`, `plan-planning`, `plan-running`, `plan-continuing`, `plan-blocked`, `plan-paused`, `plan-limit`, `plan-complete` | Concept: Plan is a document tab in the existing right pane; the transcript and composer remain visible. Automatic planning from repository context, compact tasks and source references, daemon follow-up, Stop, blocker and budget states. See [the harness preview](marketing/plan-harness/README.md). |
| `workspace` | `content-tabs`, `content-terminal`, `content-file` | Editor-style right pane with two files, two independent terminal sessions and the conversation plan. Closable tabs, horizontal overflow, `+` and open-documents menu (`--open=content-tabs`). |
| `workspace` | `team-assignment`, `team-digest`, `team-review`, `team-verdict`, `team-decision`, `team-nudge`, `team-stall` | What a team sends into its members' conversations, each as one block (`TeamTranscriptBlock`): the developer's assignment (criteria, lane, branch, who assigned it), the leader's digest (ten changes grouped by task, what needs the leader marked), the reviewer's request (criteria and the change in short), the owner's verdict (findings and the round), the leader's answered decision, and the stall watchdog's two messages: the nudge to a developer whose turn ended with its task in progress, and "Team stopped" to the leader (each open task with its owner, which wake this is), drawn as a warning. Open T-n, and a digest group's title, open the task on the team page |
| `workspace` | `turn-report` | English marketing sample: end-of-turn status, evidence, blockers, next actions and owners. Uses the existing final-answer Markdown table renderer; all release data is fictional. |
| `workspace` | `branch-locked` | A team leader's conversation: the branch under the composer has no arrow, cannot be pressed and says why in its tooltip |
| `workspace` | `machines`, `machines-reconnecting`, `machines-offline`, `machines-update`, `machines-empty`, `machines-folded`, `machines-long`, `machines-relay`, `machines-elsewhere` | Concept (`specs/003-one-window-all-machines`): every connected machine in one sidebar, each a heading over its repositories, with no picker. The conversation is one on `cinder-build` over SSH. The selected row and its heading say where it runs; the conversation header has no machine label. The other states lose the connection, need a newer FaifoEngine, have no repository, are folded, have a long name, are reached through the relay or are open in another window. The repository and worktree picker is the branch button under the composer on every workspace screen, not in the header. Samples are in `qml/shell/MachineSamples.js` |
| `workspace` | `storage-warning` | The sidebar's journal warning above Update ready; it opens Settings → Storage and clears after Compact now |
| `workspace` | `setup-cli-missing`, `setup-cli-outdated`, `setup-signed-out`, `setup-claude-signed-out`, `setup-sidecar-missing` | A provider that cannot start a turn: a new conversation with its setup guide above the composer, which keeps the draft (see Provider setup) |
| `workspace` | `setup-expired`, `setup-key-rejected`, `setup-limit`, `setup-capacity`, `setup-plan-blocked` | A turn the provider ended: the guide closes the turn, with Retry (see Provider setup) |
| `workspace` + `--open=model` or `--open=setup` | any `setup-*` | Model & context names the provider's problem with Show setup steps; `setup` opens that guide in a dialog |
| `settings` | `providers-setup` | Settings → Providers with Cursor not installed and Claude's sign-in expired; each provider shows its badge, details and the same guide |
| `atlas` | `sync` | Edit an Atlas with its flows, map and AI Chat. `sync` opens the follow-up sync flow. |
| `mobile-picker` | | Repository & worktree picker on iPhone |

FaifoCode (Lite) runs with `--edition=lite` (`qml/LiteMain.qml`): the editor of
`core/src/app` with one side panel at a time, the terminal and the two Settings
pages Lite has. The window opens on the editor with the side panel closed; an
activity-bar button or its shortcut (⌘B, ⇧⌘F, ⇧⌘G) opens that panel, and the same
button or shortcut again closes it. `--chrome=windows` or `--chrome=linux` draws the title bar and
the in-window menu bar (File, Edit, Go, Git, View, with the labels and
shortcuts of `core/src/app/MainWindowActions.cpp`); macOS keeps the system's.
The menu bar works without a pointer: F10 focuses File, Alt with the app's
mnemonic opens File, Edit, Go or View, Left and Right move between headings, and
Enter, Space or Down opens one. `--keys` activates the window to check this, so
it takes the keyboard focus for a moment; without an active window it reports
"skipped". Search reads the editor's own file sources, so each result opens its
file at a line that holds the match (Markdown in Source); the Lite smoke checks
every result. Closing the terminal's last tab hides the terminal, as in the app;
showing it again opens a new tab. The Lite smoke checks this too.

| Screen (`--edition=lite`) | States | Covers |
|---|---|---|
| `editor` | | The default: the editor with the side panel closed |
| `explorer` | `terminal`, `markdown` | Activity bar, explorer, tabs, editor, the terminal below it, `docs/licensing.md` in Preview |
| `explorer` | `welcome` | No folder open: Open Folder and recent folders |
| `explorer` | `windows`, `linux` | The same window with that platform's chrome, whatever `--chrome` says |
| `search` | `no-results` | Search in Files: matches grouped by file, the match in the accent, a line opens its file; the empty state |
| `changes` | | Source Control, as in Pro |
| `settings` | `typography` | Appearance and Typography only |

A worktree is made when a conversation needs one (Repository & worktree → Create
worktree…, a repository's menu or the New conversation card) and switched from the
conversation; the Worktrees screen only lists and cleans them up (see Review and
worktree flows). App-wide: Quick search (⌘K), the repository and worktree picker, conversation
context menu (rename, fork, change worktree, archive, delete), compact window (⇧⌘M),
update notice and toasts. Conversations carry no user tags (ADR 0117).

The Pro window has no title bar on macOS with Qt 6.9 or later (`Qt::ExpandedClientAreaHint`).
The sidebar's top band is 44 points tall, like the conversation header. It holds the window
buttons on the left (`src/MacTitleBar.mm` centres them in the band and puts them back whenever
AppKit lays them out again) and the Agent Workspace | Connections switch on the right
(`qml/shell/DestinationSwitch.qml`, the kit's segmented recipes with icons; faifo-qt's
`FaifoSegmentedControl` takes text only). The band and the conversation header stand in for the
title bar (`qml/parts/TitleBarArea.qml`): dragging their empty space moves the window, and a
double-click does the System Settings title bar action, Zoom by default, which fills the screen
without entering full screen. In full screen macOS hides the buttons until the pointer reaches
the top edge, as in other apps. `FAIFOCODE_MOCK_TITLEBAR_DEBUG=zoom` (or `fullscreen`) goes there
and back after launch and prints the button frames to stderr. The sidebar has no Agent Workspace,
Connections, Files & Editor or Source Control entries. Offscreen captures (`--screenshot`) on
macOS draw the window buttons and leave out the menus, which belong to the system's menu bar.
Older Qt and FaifoCode keep the system title bar.

The sidebar toggle sits after the window buttons (at the top left without them, and in full screen,
where macOS hides them) and stays there when the sidebar hides, as in the system's sidebar apps; View › Hide Sidebar and ⌃⌘S do the same.
The window buttons' right edge comes from AppKit (`macWindowButtonsRight`), and the sidebar never
narrows so far that its switch runs under the toggle. With the sidebar hidden, the conversation
header starts after the toggle, and the other screens get a band of the header's height above
them. `--open=sidebar-hidden` starts with it hidden; `--smoke` checks the toggle against the
switch and the header against the toggle at each zoom (`Main.sidebarChecks`).

## Review and worktree flows

Concept: nine flows that share one fixture (`qml/workflows/`). `WorkflowData.js` holds
the data, one model per flow holds the rules, and `WorkflowStore.qml` links them. The story is
`@agent/8215` working on T-6 in the worktree `feat/pending-sync`, with pull request #418.
Every send, setup, build, cleanup and rewind is simulated: the mock runs no command and changes
no file. "Mock events" in a flow plays the events and failures that a user cannot cause.

| Flow | Where to open it | States |
|---|---|---|
| Diff review to an agent | Git view of a conversation | `workspace`: `review`, `review-drafts`, `review-changed`, `review-failed`, `review-unconfirmed`, `review-sent` |
| Diff of a pull request | Pull requests → **View diff**, in a conversation or a team | `workspace`: `request`, `request-diff`, `request-drafts`, `request-commit`, `request-newest` |
| Attention | Sidebar, a repository's badge, View menu | `attention`: none, `offline`, `reconnected`, `empty` |
| Pull requests in Attention | The same list | `attention`: `pull-requests`, `pull-requests-team`, `pull-requests-choose`, `pull-requests-merged`, `build-failed` |
| Worktree setup | Create worktree, a repository's menu | `workspace`: `worktree`, `worktree-created`, `worktree-git`, `worktree-changed`, `worktree-queued`, `worktree-blocked`, `worktree-running`, `worktree-failed`, `worktree-done` |
| Builds on Runners | Open content → Build and test, "Set up or test…" on a new worktree | `workspace`: `build`, `build-waiting`, `build-unavailable`, `build-running`, `build-failed`, `build-labels`, `build-reused`, `build-moved` |
| Worktrees | View menu, a repository's menu, Settings → Storage | `worktrees`: none, `selected`, `preview`, `results`, `offline` |
| Turn history (rewind) | Open content, a conversation's menu | `workspace`: `rewind`, `rewind-ready`, `rewind-preview`, `rewind-failed`, `rewind-done` |
| The agent's browser | Show Browser in the transcript of `@agent/4583` | `workspace`: `browser`, `browser-appeared`, `browser-hidden`, `browser-waiting`, `browser-pages`, `browser-closed`, `browser-ended`, `browser-crashed`, `browser-refused` |

Quick search (⌘K) opens all but the two diff reviews and the agent's browser. Rules the models keep, each with a QtTest:

- **Diff review**: notes wait as drafts for one conversation. A note whose lines changed blocks the
  batch until the user selects lines again. A failed send keeps the drafts, and a retry has the
  same batch ID, so it arrives once. Batches of several diffs can be on their way at once. The team's own task review does not change.
- **Diff of a pull request**: what lies between the two ends of the request, from
  `PullRequestData.js`, never a worktree's files. The header names the repository, the number and the
  commit. Notes belong to the request and the commit they were written on, apart from those on the
  worktree and on other requests. A new commit is announced and changes nothing until the user
  opens it; then each note follows its lines or asks for new ones. The preview and the
  message name the Developer, the request and the commit. From a team's list the diff opens at the
  Developer, and #424 asks first which one that is. The team's review state does not change.
- **Attention**: one entry for each decision ID, however often it is reported. Opening an entry does not
  answer or dismiss it; only a finished result is read once opened. Entries of an offline
  machine are read-only until it reconnects.
- **Pull requests in Attention**: a conversation has one entry. Checks, conflicts, reviews and new comments
  update a line on it; they add no entry and no count, and the entry keeps its group and its
  question. A conversation joins the list only when it is not there yet. Repeated events and
  results for an older commit change nothing. Attention only tells and opens: it starts no agent turn,
  writes nothing to GitHub and does not change what a team does. A request that serves two tasks
  (#424) asks on the team's page which conversation it is for.
- **Worktree setup**: a new worktree can be read, edited and reviewed at once. Its conversation moves
  there, so Git, builds and Attention follow it. In another repository a new conversation takes the
  worktree. When it is cleaned up, the conversation goes back to where it was, and the diff and
  its notes are gone: a worktree made again for the branch starts empty. No two worktrees on a
  machine share a folder: a second branch with the same last part gets its whole name. Setup is off
  until the user asks for it, and one setup at a time runs on a machine; the others wait. The
  commands come from a YAML file in the repository's `.faifocode` folder, as the base branch has
  it, so Settings has no page for them. The file's name and keys are not decided yet. An
  approval covers exactly the commands, script content, folder and machine or Runner label it was
  given for. A setup whose commands change while it waits does not run until the user approves the
  new ones. Every setup can be opened again, and a retry starts at the command that failed.
- **Builds on Runners**: a proposal, with made-up Runners. The user picks this machine or a
  Runner label. All teams share the Runners. A build waits for a free one, learns its machine
  only then, and never moves to the user's machine by itself; the mock promises no order between
  teams. One build takes a snapshot, checks for files from an earlier run, sets up if they do not
  fit, builds and tests. Those files fit only on the same Runner, for the same worktree and setup.
  A build of a worktree that was cleaned up can only run its snapshot again. When the commands
  changed since, the approval asks again and still runs that snapshot. A failure stays in
  Attention until the same worktree and label are built again, or the user dismisses it.
  A failed setup stops the later steps and adds a line to the conversation's entry in
  Attention, with no change to what the team does.
- **Worktrees**: work in progress, notes that are not sent, uncommitted files, unpushed commits, an open pull request or an offline machine
  keeps a worktree. Cleanup checks each one again and reports a result for each.
- **Turn history**: files that the user changed stay. The other files all change or none
  do, and the rewind can be undone. Undoing it leaves what was edited after it, and that keeps the
  worktree. Once the worktree is cleaned up there is nothing to go back to.
- **The agent's browser**: each page the agent opens is a tab with only the page's picture in it. A
  new tab never takes the focus, the current tab or a hidden pane, and Show Browser in the transcript
  brings the agent's page to the front. When a page is over, the tab in front keeps the last picture
  until the next page takes its place. The agent's pointer is a dart in the accent colour with the
  provider's name, so nobody takes it for their own. The picture takes no input.

To walk through the whole story in one window, start without a state so nothing resets:

1. Open **Offline settings** (`#8215`), choose **Git**, select lines in `SyncQueue.cpp`, add notes and send them.
2. Click the repository's badge and answer or open what waits.
3. In **Attention**, play **Mock events** and see the pull requests change on their conversations, until #418 merges.
4. Choose **View → Worktrees**. `feat/pending-sync` stays while its agent works: play
   **Mock events → @agent/8215 ends its turn**, then select it and clean it up.

```sh
FaifoCodeMock                                                  # the walk above
FaifoCodeMock --screen=workspace --state=review                # one flow, from its start
FaifoCodeMock --screen=workspace --state=request               # two pull requests of one Developer
FaifoCodeMock --screen=attention --state=pull-requests-team
FaifoCodeMock --screen=workspace --state=build                 # two teams, one pool of Runners
FaifoCodeMock --screen=workspace --state=browser               # then Mock events in the transcript
FaifoCodeMock --screen=worktrees --state=results --dark
QT_QPA_PLATFORM=offscreen ctest --test-dir build/mock -R 'mock_flow_|DiffReview|RequestDiff|Attention|PrStatus|Worktree|Builds|Rewind|BrowserWatch|WorkflowStore'
```

`mock_flow_*` drive the flows with mouse and keyboard, in light at 1440 × 900 and in dark
at 1024 × 640 with zoom 1.25. Renders: [evidence/workflows](evidence/workflows/README.md).

## Scheduling design prototype

The round-2 design creates schedules **only from New conversation or New team**.
Schedules is a reusable **non-modal management window**, opened from **View → Schedules…**
(⇧⌘J / Ctrl+Shift+J), the composer clock or an existing team schedule's management action.
It provides list/detail/history, Run now, Pause/Resume, Edit and confirmed Delete. Its empty
state explains where to create schedules. There is no create action in that window and no
new sidebar navigation entry, sidebar clock or conversation-header clock.

The composer clock sits immediately to the right of the Context/Limit ring, with the same
visible diameter and vertical center. In a new, unsent conversation it opens Send now, At a
time and Repeat options. With no applied schedule it always starts at **Send now**, hides
the time/repeat fields and leaves the clock inactive. Reopening restores an applied choice;
Cancel preserves it. More contains busy/missed policies. Applying a schedule activates
the clock. Send keeps its normal appearance and label, and saves the schedule when pressed. Existing conversations show
this clock only when they have a schedule, with Edit, Pause/Resume and Open in Schedules.

New team's Schedule section combines Start (Right now or Scheduled, 1 minute–30 days) and
Repeat (Off, daily, weekdays, weekly or every N hours). The recurring work order follows
the goal until edited. Existing locked roles, per-role model/effort and permissions remain.
Team pages expose manage-only Schedules; a waiting team uses a separate, inactive fixture.

`--screen=schedules` opens the manager. States: `empty`, `failure`, `team`, `edit`, `weekly`,
`new-conversation` (edit an existing new-conversation target), `validation`, `policies`, `delete`.
Workspace states: `schedule-new` (default Send now), `schedule-repeat` (explicit Repeat example), `schedule-at`, `schedule-more`, `schedule-weekly`,
`schedule-ready`, `schedule-existing`, `scheduled` and `schedule-failure`. Team states:
`scheduled` (waiting) and `recurring` (active history). New team dialogs use
`--open=new-team`, `new-team-scheduled`, `new-team-repeat`, `new-team-members`,
`new-team-start-invalid` or `new-team-repeat-invalid`. A wrong start or repeat says so under its own
field, and no start or next run is shown for it.

All scheduling UI and synthetic samples are English. The fixture clock is **13 November
2026, 15:00 Asia/Ho_Chi_Minh**. Three fixed-offset zones make previews reproducible.
Creating, editing, pausing, searching, deleting and running schedules change memory only.
This prototype has no persistent scheduler, provider access, background execution or team
wake-up integration.

Run checks and capture evidence without visible windows:

```sh
QT_QPA_PLATFORM=offscreen ctest --test-dir build/mock --output-on-failure
QT_QPA_PLATFORM=offscreen build/mock/FaifoCodeMock.app/Contents/MacOS/FaifoCodeMock --edition=lite --smoke
python3 mockups/qt/tools/capture_schedules.py build/mock/FaifoCodeMock.app/Contents/MacOS/FaifoCodeMock
```

`--check-state` validates a requested startup state and exits. Startup checks and screenshot
captures reject QML errors and invalid evidence (including an incorrectly populated empty
state, hidden policy controls or composer controls outside the minimum-width layout).

Every native review run must pass `--display=secondary`. The mock places owned windows
before showing them and refuses an unavailable requested display. `--screenshot` captures
the schedule window when open; `--size` also sizes that window. The minimum main window
is 1024 × 640; Schedules supports 900 × 600.

See [the scheduling evidence index](evidence/schedules/README.md) for all 62 light/dark
captures, minimum-size views, state arguments and a SHA-256 manifest.

## Transcript content types

The `claude`, `codex` and `cursor` transcripts follow the shapes in a six-week daemon
journal (88 conversations). The counts are completed items and events; the text in the
fixtures is made up. `qml/TranscriptFixtures.qml` maps each journal event to a block type,
`qml/parts/TranscriptBlock.qml` draws the blocks and `qml/parts/TranscriptActivityItem.qml`
the steps of an activity group.

| Content | Journal source | Claude | Codex | Cursor |
|---|---|---|---|---|
| User message, with images, from another conversation | `user.message` (`images`, `agent_messages`) | ✓ | ✓ | ✓ |
| Steer while running, queued message | `turn.steered`, `turn.queued` | ✓ | ✓ | – |
| Commentary between steps | `agentMessage` phase `commentary` | 58k | 6.7k | – |
| Final answer (Markdown, tables, code) | `agentMessage` phase `final_answer` | 2.5k | 1.2k | 16 |
| Command with output, exit code, duration, live output | `commandExecution`, `command.output_delta` | 62k (Bash) | 63k | 270 (Bash) |
| Read, search, list (Codex command actions) | `commandActions` read / search / listFiles, Claude `Read` | Read 1.8k | 35k | – |
| File edits with diff (add, update, delete, move) | Codex `fileChange`, Claude `Write`/`Edit` | 2.4k | 3.5k | – |
| Browser tool with captures, failures | `faifocode_browser.*` (dynamic or MCP tool) | 11k | 38k | 11 |
| Other MCP tools (agents, docs, node/cua REPL) | `mcpToolCall`, `mcp__*` | ✓ | ✓ | – |
| Web search, open page, find in page, fetch | `webSearch`, `WebSearch`, `WebFetch` | 480 | 724 | – |
| Viewed image, generated image with prompt | `imageView`, `imageGeneration` | – | 661, 431 | – |
| Reasoning (summary always empty) | `reasoning` | – | 44k | – |
| Wait, monitor, scheduled wake-up | `sleep`, `Monitor`, `ScheduleWakeup` | 200 | 813 | – |
| Loaded tools, skills, stopped background task | `ToolSearch`, `Skill`, `TaskStop` | ✓ | ✓ | – |
| Subagent | `Task` | – | – | ✓ |
| Question: answered, deferred, expired (pending: `workspace/question`) | `approval.requested` kind `input`, `question.*` | 128 | 211 | – |
| Approval: command, MCP tool, provider tool | `approval.requested` other kinds, `approval.resolved` | 2 | 24 | 5 |
| Agent message: request, reply, notice and their states | `agent_message.state` | ✓ | ✓ | – |
| Compaction, provider/model change, fork, worktree change | `contextCompaction`, `session.*`, `conversation.context_changed` | ✓ | ✓ | ✓ |
| Reconnecting, turn-ending error | `runtime.error` (`will_retry`) | ✓ | ✓ | ✓ |
| Turn end: completed, stopped, failed; Claude cost | `turn.completed`, `usage.session` | ✓ | ✓ | ✓ |
| Detail trimmed by journal compaction | ketvietlab/faifocode#128 | ✓ | – | – |

## Teams

A concept, not built in the app: several conversations that share one goal. Agent messaging
(ADR 0027) has no owner of a task, no roles and no shared view of the work; a team adds them.

- **In the sidebar** a team is a folder inside its repository (`qml/shell/TeamFolder.qml`), beside
  the conversations that belong to no team. The folder lists its members' conversations (leader,
  developers, reviewer), each with its role as its only tag. The icon folds it, the name opens
  the team's page, and the count is the decisions that wait for the user. A conversation belongs to one team at a time.
- **Creating and changing a team** starts in the sidebar. A repository's `+` (or a right click)
  offers New conversation and New team…. A team has one leader and one reviewer, always; New team
  asks for a name, a goal, an integration branch, who merges a reviewed task into it (the leader or
  the user; the team menu changes it later), the number of developers (one to five) and the
  model and effort each role uses, from the app's Model & context dialog. The reviewer's dialog
  offers Claude, which keeps a review read-only (ADR 0067); Codex reviews only when the team
  starts members with Full access, and FaifoCode checks the branch after each review
  (faifocode#295). Create starts every
  member as a named conversation (Lead *team*, Developer 1, Reviewer 1); developers have no lane
  until the leader gives one. Add member starts one more developer: its lane, its agent and a
  required name. A conversation that already exists joins without a dialog, as a developer:
  dragged onto the team's folder, or from its menu's Add to *team*. The role is the
  conversation's only tag, locked, in the sidebar; the team sets it and the
  conversation cannot change it. A member's header has no Reviewer choice: its
  team's reviewer reviews it. A team folder shows Add member and its menu (Open team,
  Add member…, Delete team…) while hovered or focused, and on a right click; a conversation's menu
  has Add to *team* or Remove from *team*…. The page repeats them: Add member, a member's Remove
  from team… and the team menu's Delete team…. Deleting a team or removing a member keeps the
  conversations; a removed member's open tasks become unassigned. A team keeps its leader, its
  reviewer and at least one developer, and has five developers at most; an action that would break
  that is disabled and says why. A conversation joins only a team of its own repository. The
  conversations New team and Add member start are kept beside the fixtures' (`Main.started`), so
  they outlive their team.
- **Checks**: `--smoke` drags a conversation onto a team's folder with the pointer, then runs
  `TeamsScreen.selfCheck`: a removed member and a deleted team leave their conversations, team ids
  stay unique after a deletion, one to five developers, no join across repositories.
- **The page** (`qml/screens/TeamsScreen.qml`) answers three questions in order: what waits for
  the user, where every task stands, and who holds what.
- **Leader**: one conversation that assigns tasks, orders the merges into the team's integration
  branch and is the only one that reports to the user. It also writes the requirements (the
  acceptance criteria of each task) unless New team turns that off. It neither codes nor reviews.
- **Developer**: owns a lane, a named set of path prefixes. An edit outside the lane is flagged on
  the task ("Outside its lane"); the leader decides who makes that change.
- **Reviewer**: one or two conversations that check the tasks against the acceptance criteria
  and never merge. One keeps up with two or three developers. At four the page says reviews will
  queue and offers a second reviewer (`teams/large`). With two, each task in review goes to one
  of them. The page shows what each one reviews and its queue (`teams/two-reviewers`). New team
  chooses none, one or two; Add a member adds the second (`--open=add-reviewer`).
- **Context limits** (in the app too: `TeamContextSettings`, `TeamMembersFields`). In a new team the
  leader's limit is 150,000 tokens unless changed; a team made before the limits keeps 150,000 for
  each role. Developers and reviewers
  start on *Native*: the team sets no limit, and each conversation's own Auto-compact, as its
  provider runs it, is the only one. Any role can take Native, a usual value or a typed one. The
  words keep two things apart: with a limit the leader and the reviewers *compact* after a turn that
  ends above it, and a developer at or above it *starts a new context* the next time the team wakes
  it. The developers' turns (12) and rest (60 minutes, when the context holds at least 50,000
  tokens) do that too, with Native as with a limit, and the forms say so. New team has each role's limit in its Members row, right of the model and effort
  (under them in a narrow dialog); with no reviewer (0) the reviewer's is disabled and says the
  leader reviews. Team actions › Context… changes them later and adds the turns and rest, whose 0 is
  *Off*. See "Context limits" below for its states.
- **New team's form** puts its short fields in a grid of four columns, two or one, as many as fit
  (`TeamFieldGrid.qml`, `TeamField.qml`). Labels sit above the controls, a control is as wide as
  its content, and one line of help, or the error in its place, is under it. Merging and permissions
  stay in view; the rest is behind an info button that also opens on keyboard focus. Name and Goal
  keep the whole width.
- **Task**: one owner, who also holds its worktree; To do, In progress, In review, Blocked or Done;
  its branch, worktree, pull request and what it depends on. Only the leader changes the
  acceptance criteria, and a change is recorded in the task's history. Hand over changes the owner,
  who receives all of that.
- **Waiting for you**: a question that changes the product waits here with its choices instead of
  in one conversation. The answer goes to the leader and to the owner of the task it blocks.
- **Updates**: task changes wake nobody; the leader reads them as one digest when its turn ends.

- **In a transcript**: the daemon's messages to a member (assignment, digest, review, verdict,
  decision) are blocks, not paragraphs (`workspace/team-*`). Each is one accessible item named by
  its kind and title. A client that does not know a kind shows the message body as text.
- **Ready to merge**: a task that passed review with every criterion met. Under the `user` merge
  setting the team asks "Merge T-n?" in Waiting for you (`teams/ready`).
- **Paused**: a team that used its automatic turns says so above its decisions and asks whether to
  go on (`teams/paused`).

Not drawn yet: a team on the phone. faifo-qt has the group header whose name activates instead of
folding (faifo-qt #47); Porto Faifo Symbols still needs a team icon (the mock uses `bot`).

- **Content as a team writes it** (`--state=live`). The page never scrolls sideways. A decision
  whose choices are sentences (any choice over 28 characters) lists them as rows, one choice a
  row, the recommended one marked and first; short choices stay buttons. A task's dialog is 640
  wide and scrolls; its description is Markdown, cut at about seven lines with Show all. An
  update shows three lines and Show more. Below 860 the role moves beside the member's name and
  the status column goes; lanes, paths and titles elide.

### Context limits

`qml/parts/TeamContext.js` holds the defaults, ranges and wording, `TeamContextLimit.qml` one
limit, `TeamMembersFields.qml` New team's members with theirs and `TeamContextDialog.qml` the settings.
A typed limit is a whole number, plain or grouped (`250000`, `250,000`): 100,000 to 1,000,000
tokens, 4 to 100 turns, 5 to 1,440 minutes. A typed 0 is refused; Native (a context size) and Off (turns and rest) are choices of their own. Save is on
only for a valid change.

| `--screen=teams --open=` | Shows |
|---|---|
| `team-actions` | The team's menu with Context… and its summary |
| `team-context` | The settings at their defaults, ready to click through |
| `team-context-preset`, `-custom`, `-invalid`, `-native` | A usual value, a typed one, two refused numbers, every role on Native with turns and rest off |
| `team-context-refused` | A change ready to save. The first Save fails, the second works |
| `team-context-saving`, `team-context-error` | A save that never ends (Close leaves it), and one that has failed |
| `team-context-no-reviewer` | A team whose leader reviews |
| `new-team-context` | New team at its defaults; scrolled to the members in a low window |
| `new-team-context-custom`, `-invalid`, `-native`, `-no-reviewer` | The same states in New team; `-invalid` is also without a name and with too few automatic turns |

New team opens with a notice, before the name, that teams are for enterprise-scale work and that a
small or quick task needs one conversation. New team and Team actions › Review… (`--open=team-review`)
have the app's choice about minor findings, on by default: the developer fixes p2 and nit findings
and checks the work again without another pass; a p0 or p1 finding goes back to the reviewer.

`--open=team-context --check-state`, `--open=new-team-context --check-state` and
`--open=team-review --check-state` play the forms by keyboard and measure their text; CTest runs them in light at full size and in dark at 1024 × 640
and zoom 1.25, New team and Review… also at zoom 1.5, and all with a Vietnamese team. Captures: [evidence/team-context](evidence/team-context/README.md).

## Provider setup

`qml/Fixtures.qml` (`providerSetup`) lists what stops a provider and how the user fixes it;
`qml/parts/ProviderSetupCard.qml` draws the guide: what happened in plain words, the
provider's own message, numbered steps with the exact commands, and one primary action.
Each command can be copied. In the app, Type in Terminal types it into a terminal beside the
conversation for the user to run with Return, and FaifoCode never runs it; in the mock it only
shows a toast. Codex and Cursor sign-ins stay with their CLIs; the optional Anthropic API key is
the one credential FaifoCode saves (Keychain, Settings → Providers). Check again
and Retry walk the live states (checking, failing once more for `cli-missing`, fixed). The
same guide appears in Settings → Providers, which drops the turn-only steps.

Hiding the guide above the composer is never a dead end: the model button then shows a
warning, Model & context shows the problem with Show setup steps (for any provider tab, not
only the conversation's), which opens the guide in a dialog, and Send brings the guide back
while keeping the draft. A new setup state shows a hidden guide again.

| State | Provider | What the daemon reports | Guide |
|---|---|---|---|
| `cli-missing` | Cursor | Version check `missing`; `CursorAdapter::missingExecutableMessage` | `curl https://cursor.com/install -fsS \| bash`, `agent login`, Check again |
| `cli-outdated` | Codex | Version check `outdated` (below `minimum` in `provider-compatibility.json`) | `npm install -g @openai/codex@latest` or `brew upgrade codex` |
| `signed-out` | Codex | The CLI has no account | `codex login`, or `codex login --with-api-key` from standard input |
| `claude-signed-out` | Claude | Credential source `none` (`ClaudeCredentials::observe`), a cached observation from the last query, not a fresh probe | Claude Code `/login`, or an API key in Settings → Providers |
| `sidecar-missing` | Claude | `provider_unavailable`: "Claude Agent SDK sidecar was not found." | Reinstall FaifoCode from Settings → Updates (see #124) |
| `expired` | Claude | `runtime.error`: "Failed to authenticate: OAuth session expired and could not be refreshed" | `/login` again, Retry |
| `key-rejected` | Claude | HTTP 401 on the explicit credential check: "Anthropic rejected this API key." (not yet a turn `runtime.error`) | A new key in Settings → Providers |
| `limit` | Codex | `runtime.error`: "You've hit your weekly limit · resets …" | Wait for the reset (Limits), or another provider |
| `capacity` | Codex | `runtime.error`: "Selected model is at capacity." | Choose another model, Retry; not flagged in Settings |
| `plan-blocked` | Cursor | `CursorAdapter::planLimitMessage` | `agent login` with the right account, or Auto |

The mock's checks and retries are timers, not evidence of these backend behaviours (#170). The
quoted texts are the ones the daemon and the providers write (seen in a daemon journal
or in the source); the email address and the times are made up.

## Changing the mock

- Use kit components. When the mock needs one the kit lacks, add it to
  faifo-qt first (Widgets and Quick twins), then bump the pinned commit.
- Colours come from `FaifoTheme.t` tokens; lengths go through
  `FaifoTheme.px(value, FaifoTheme.zoom)` so zoom applies.
- Keep `--smoke` at zero QML problems.

## Connections captures

The signed-out Connections introduction shows this mock and the FaifoCode App mock answering a
question (`assets/connections/{desktop,mobile}-question-{light,dark}.png`). Capture them again
when either screen changes. Run the commands from the repository root:

- Desktop: offscreen on macOS, rendered at 2× and scaled to 1440 × 900. `--product-shot` leaves
  out the mock's Brand destination and drawn window buttons (the introduction draws its own title
  bar). The screen in `offscreen.json` must be large enough for the window, or it is clamped:

  ```sh
  echo '{"screens":[{"name":"capture","x":0,"y":0,"width":3840,"height":2400,"logicalDpi":72,"logicalBaseDpi":72}]}' > offscreen.json
  for theme in light dark; do
    QT_SCALE_FACTOR=2 QT_QPA_PLATFORM=offscreen:configfile=offscreen.json \
      build/mock/FaifoCodeMock.app/Contents/MacOS/FaifoCodeMock --screen=workspace --state=question \
      --size=1440x900 --product-shot --$theme --screenshot=desktop-$theme@2x.png
    sips -z 900 1440 desktop-$theme@2x.png \
      --out mockups/qt/assets/connections/desktop-question-$theme.png
  done
  ```

- Mobile: a private mobile mock, at 393 × 852 CSS pixels and 2×,
  with focus moved off the sheet's Close button. Its sample repository is named as this mock's
  (`cinder-trail`).

The desktop app's Connections page (`RemoteConnectionsIntro`) shows the same files as resources
under `:/connections`, so a new capture updates both.

The captures are taken on macOS. Off macOS the app repaints the desktop capture's machine name and
quick search keys (`RemoteConnectionsIntro::desktopCapture`); if a new capture moves either label,
update `captureMachineArea` or `captureShortcutArea` (`RemoteControlViewTest` fails until then).

## Mermaid and the image viewer

A ```` ```mermaid ```` fence in an answer or a Markdown file (`parts/MarkdownView.qml`) shows its
source by default, as the app does. The Source | Mermaid switch shows the diagram, and a click
opens it in the kit's image viewer (`FaifoLightbox`). Captures, viewed and generated images and
images attached to a message open there too.

The mock does not run mermaid-cli. Its diagrams (`mermaid/*.mmd`) are rendered ahead of time
with the app's Mermaid configuration (`core/resources/mermaid`):

```sh
python3 tools/render_mermaid.py   # needs mmdc on PATH; writes assets/mermaid/*@2x.png
```

A fence that is not one of these samples stays source only.

## Assets

## Sidebar tree (concept)

The repository list is a tree, drawn by mock-local parts until the design is approved; they
then move into faifo-qt (both layers) as a tree row beside `FaifoGroupHeader` and
`FaifoConversationRow`. Two earlier concepts were dropped: second lines with tag chips (#535),
and a flat list of labels without icons or guide lines. The tree follows Jay's design idea,
without its "Teams (n)" level: a team is a branch of its repository, directly.

- **A repository is the root** (`qml/shell/SidebarRepoHeader.qml`): a chevron that folds it,
  a folder, the name in small capitals, and the count of its conversations, which stays.
  Folded, one dot says that something inside waits for the user. `+` shows on hover or focus,
  left of the count, and offers a new conversation or a new team.
- **A team is a branch** (`qml/shell/TeamFolder.qml`): the chevron folds it, the name opens
  the team's page, the count is its members. A warning mark before the count and a semibold
  name say that a decision waits for the user. The highlight of a selected team starts right
  of the chevron.
- **"Conversations (n)"** (`qml/shell/SidebarSection.qml`) labels the conversations that
  belong to no team, with `+` for a new one. It shows only where the repository also has
  teams; a repository without a team lists its conversations directly.
- **Every conversation is one line** (`qml/shell/SidebarRow.qml`): the state's own mark and
  colour, the title, `#number`. Finished and unread is a dot and a semibold title. Role,
  state in words, what started the turn and worktree are in the hint of a resting
  pointer and in the accessible description.
- **Guide lines** run under a chevron's centre for as long as what it holds: one for the
  repository, one for each team. A row's highlight starts right of its guide line.
- **Two text edges.** The repository's name, the "Conversations" label and the titles of its
  own conversations start together; a team's name and its members' titles start together,
  one level in, and a team's icon stands over its members' marks. `--smoke` checks these
  edges and that every conversation is one line high (`Sidebar.layoutProblems`).
- "Show N more" says how many it adds.

`--open=repo-folded` folds every repository for a capture of the labels alone.

The sidebar and the welcome of a new conversation show the FaifoCode logo, a drawn word shared
with the desktop app (`core/assets/brand/faifocode-logo-*.svg`). The application icon is a drawing
too (`assets/brand/faifocode-icon*.svg` at the root); the Brand screen loads it from there. The
logo, the icon and their derivatives are trademarks, all rights reserved; no licence is granted
(see [TRADEMARKS.md](../../TRADEMARKS.md)).

The names FaifoCode and FaifoCode Pro are trademarks and are not licensed.

## Approved brand reference

Open **Brand** in the sidebar (`--screen=brand`). It shows the logo beside 17, 32 and 64 px
type on light and dark backgrounds, the application icon at 16–128 px and the light and dark iOS
icons at 60 pt. Jay chose the drawn word on 2026-12-22 and asked for no mark in it, and chose the
icon on 2026-12-23.

The icon is two angle brackets that lean like the F of the logo, with the bridge of its e between
them, on a ground from `#0A47FF` to `#020C57`. The files hold curves only.

The product is **FaifoCode** (FaifoCode Pro). `qml/parts/BrandData.js` holds the branding
data: the name and editions, the drawings and their proportions, the light and dark colours,
the icon files and the rights notice. `BrandLockup` draws from it, and the Brand screen's
**Branding data** section lists each value with a Copy button and copies all of it as JSON
(`Mock.copyText`).

The logo's letters come from the FaifoApp logo, and its bridge is the bar of the e. It fills a
box 1.45× as high as the type size it stands beside, the height the earlier lockup had, so it
takes the same place in every layout. "Faifo" is `#020C57` (white on dark), "Code" `#003BEC`
(`#3563FF`) and the bridge `#3F8BFC` (`#01C6FC`). Its files hold curves only: no font draws it.


Agent message cards share the same bordered surface in both directions. Incoming
headers use `From @agent/NNNN · Title · Provider`, or the system/team name;
outgoing headers retain Message/Reply/Notice to. Bodies are selectable plain text,
collapsed to four lines with explicit Expand/Collapse controls. Task links stay directly available in the collapsed card. Structured team
details and task links appear on expansion. Owner input keeps its user bubble.

### Team Planning

See the [flow and fixture boundaries](team-planning.md). Run these in the Pro
mock with `--screen=teams --state=planning-STATE`:

| Flow | STATE |
| --- | --- |
| Prefilled New team with Planning on or off | `create`, `create-off` |
| Empty round or editable draft | `empty`, `draft` |
| Owner scope, reviewer review, requested changes | `owner`, `review`, `changes` |
| Current approval or approval invalidated by an edit | `approved`, `stale` |
| Merge pending, recoverable error, ready to publish | `merging`, `merge-error`, `merged` |
| Existing plan and tasks, reopened round, owner impact decision | `active`, `reopened`, `impact` |
| Long name/path and a missing Atlas reference | `missing-reference` |

```sh
FaifoCodeMock --screen=teams --state=planning-impact --size=1440x900
FaifoCodeMock --screen=teams --state=planning-impact --size=1024x640 \
  --dark --zoom=1.25 --screenshot=planning-impact-dark.png
QT_QPA_PLATFORM=offscreen ctest --test-dir build/mock --output-on-failure
QT_QPA_PLATFORM=offscreen FaifoCodeMock --smoke
```

The role-prefixed controls play different actors in a local fixture. They do
not grant real permissions or represent working Git, review, scheduling,
checkout locking, daemon, or provider functionality. The editor previews the
same Markdown saved by the board's draft control. The Atlas action opens the
mock's existing sample Atlas, not an external file. Use Settings → Appearance
to change color scheme, follow system, or zoom without resetting the board.
