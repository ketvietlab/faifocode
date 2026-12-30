# 0144: A Linux machine reached over SSH opens in its own window with the full workbench

Status: accepted; "A window belongs to one machine" is replaced by
[One window and one sidebar hold every machine](2026-12-30-one-window-for-every-machine.md)
Date: 2026-12-16

Amends [ADR 0119](0119-remote-machine-composition.md) "Binding to the selected
machine" and its Desktop composition consequence (T-14) for the SSH route. The
hosted-service route keeps the ADR 0119 composition until it carries the
operations below. Builds on [ADR 0124](0124-consented-ssh-daemon-installation.md)
(the managed install over SSH).

## Context

ADR 0119 shows a selected Linux machine inside the current window through
`MachineWorkspaceView`. That view has its own transcript, composer, sidebar
rows and approval cards. It has no Editor, no Source Control and no Terminal,
and it looks and behaves differently from This Mac's Agent Workspace. Users
expect a Linux machine to work the way This Mac does: Chat, Editor and Git,
with the same controls.

A spike pointed an unchanged Desktop at a Linux daemon's socket forwarded over
SSH:

- The sidebar and the Chat transcript rendered unchanged. The SSH route speaks
  the daemon's local protocol, so live events, the user's own messages and
  paging behave as on This Mac.
- Source Control and the Editor were empty. `GitService` runs `git`, and the
  Explorer and `Document` read files, on This Mac's disk.
- Several checks refused work that the remote daemon could do:
  - a worktree folder tested with `QFileInfo` on This Mac ("Worktree missing");
  - a provider CLI looked for on This Mac.
- The local-mode `DaemonClient` asked the older remote daemon to replace itself
  (`daemon.prepare_upgrade`), and the idle daemon exited.

Other tools take one of two approaches:

- **A window per host.** VS Code Remote-SSH and Zed open a window per remote
  host. Everything in that window, including files, Git and terminals, runs on
  the host.
- **One UI, swapped transport.** Claude Desktop and the Codex app keep one UI
  and swap only the transport and the file access underneath.

## Decision

### A window belongs to one machine

A `MainWindow` is bound to one machine for its whole life: This Mac, or one
Linux machine reached over SSH, named by its machine id (the daemon host key
fingerprint, ADR 0119 "Machine identity").

- **Picking a machine.** Picking an SSH machine in the machine picker raises
  that machine's window, or opens one.
- **Picking This Mac.** In a machine window, picking This Mac raises the most
  recently active This Mac window, or opens one.
- **New Window.** New Window keeps opening a This Mac window.
- **One window per SSH machine.** Every window on that machine would show the
  same machine, and two would compete for the same conversation.
- **A This Mac window is unchanged.** A hosted-service machine is still shown in
  it through `MachineWorkspaceView` (ADR 0119).
- **Identification.** The window title and the activity bar name the machine,
  so a machine window is never mistaken for This Mac.
- **Connection states.** ADR 0119's connection states apply to the whole
  window:
  - Reconnecting keeps the last state visible and read-only.
  - Offline shows the reason, with Connect.
  - The window never falls back to This Mac's disk, processes or daemon.
- **Lifetime.** Closing a machine window does not disconnect the machine:
  `LinuxMachines` owns the SSH connection (ADR 0119 "Ownership").

### Every surface reads its window's machine

A machine window uses the same widgets as a This Mac window. Only the source
underneath changes. A surface that has not moved yet is shown disabled, with
"Not available on Linux machines yet." as the reason (ADR 0119 "Parity"). It is
never hidden, and it never reads This Mac.

1. **Chat (phase 1).**
   - **Daemon client.** `CodexAppServer` uses the machine's `DaemonClient`: the
     SSH backend's remote-mode client, shared and not owned. This Mac's
     window keeps its own local client.
   - **Sidebar.** Repositories come from the machine's `listRepositories`.
     Conversations come from that same `AgentSessionManager`.
   - **Adding a repository.** Add repository asks for the absolute path of a
     checkout's root on the machine and sends `workspace.register`; the
     daemon checks it, as for `faifoctl workspace add`. This Mac's folder
     picker is never used there.
   - **Views.** The header keeps the Git | Editor | Chat switch. Git and
     Editor refuse with the reason until phases 2 and 3; the switch stays on
     Chat.
   - **Paths.** Paths are the host's paths, normalized lexically. They are
     never canonicalized against This Mac.
   - **Worktree and provider checks.** Whether a worktree exists comes from
     the daemon (`workspace.list` `available`, or the session's own state).
     Whether a provider is ready comes from the daemon's
     `provider.runtime_status`.
   - **Upgrades.** A machine window never asks a remote daemon to upgrade or
     stop. The adopted client already never does.
2. **Git (phase 2).**
   - **Seam.** `GitService` sends every command through `runGit()`. A machine
     window gives it a runner that sends a local-protocol `git.run` request to
     the daemon.
   - **Execution.** The daemon runs the command in a registered worktree with
     the read path's hardened environment. It accepts only an allowlist of
     subcommands and options.
   - **Refresh.** Refresh comes from daemon watch events, not from a
     `QFileSystemWatcher` on This Mac.
   - **Wire contract.** [Git integration](../git.md#linux-machine-windows-over-ssh)
     lists the supported command forms and error and byte encoding rules.
3. **Editor (phase 3).**
   - **Interface.** `core/` gains a workspace file system interface: stat,
     list, read, write (atomic, against an expected revision), rename, remove,
     make directory, watch and search.
   - **Local implementation.** It keeps today's `QFile`, `QSaveFile` and
     `QFileSystemWatcher` behaviour, so Lite is unchanged.
   - **Remote implementation.** Pro adds one over local-protocol `fs.*`
     requests.
   - **Consumers.** The Explorer, `Document`, Quick Open, Search and the image
     view move onto the interface.
   - **Boundary.** `core/` gains no edition check (`AGENTS.md`).
4. **Teams.**
   - **Source.** The team directory sends every request to the window's daemon
     and follows its `team.*` events. This Mac's teams never show in a machine
     window, nor a machine's in a This Mac window.
   - **Paths and drafts.** Repository paths are compared lexically, and the
     repository of the worktree on screen comes from the machine's worktree
     list. The form that lists and creates worktrees asks the machine's daemon
     (`git.worktrees/1`); without it, a new conversation starts in the
     repository. Unsent decision answers are stored per machine, because each
     daemon numbers its own teams.
   - **Placement folder.** Only the daemon can tell that the folder a team is
     listed under is gone or is now a linked worktree. Its team documents then carry
     `sidebar_repository_shown`, the repository the team is listed in instead, and
     the window follows it. Without the field the saved placement is used. A
     repository is removed only when the teams the daemon would delete, by id, are
     the ones the window shows under it. A daemon that has teams but does not name
     them removes only a repository with nothing to delete, and needs an update for
     any other. The same holds in a This Mac window. A member stays listed under its team when the repository its own
     conversation was created in is removed.
   - **Away.** The last known teams stay visible and read-only. A change is
     refused, also one confirmed in a dialog that was already open; it is never
     queued for the reconnection.
   - **Worktrees.** Only the machine's daemon removes them, and only those of
     done tasks. This Mac's `git` is never run on a machine's path, so the option
     to discard changes is not offered there.
5. **Terminal.** A pseudo-terminal on the host has its own daemon operations
   (`pty/1`). On a daemon without them the window says to update FaifoEngine and
   never opens a shell of This Mac instead.
   Decided in [A Linux machine's terminal runs in its daemon](2026-12-22-linux-machine-terminal.md).

6. **Schedules and Pull requests.**
   - **Daemon client.** `MainWindow::windowDaemon()` is the one place that picks
     the daemon: the machine's in a machine window, This Mac's elsewhere. It is
     null when the machine's client is gone, never This Mac's instead.
   - **Schedules.** The daemon runs a schedule in the zone its rule names, on the
     machine. `daemon.hello` minor 1 carries the machine's `time_zone`, so the
     window names the zone of each time when the two computers differ. Creating
     a schedule still starts from This Mac's zone, and the machine's is offered.
   - **Pull requests.** The daemon asks GitHub with its own `gh`. Its snapshot
     says `reason` `gh_missing` or `gh_signed_out` when that is why nothing was
     read; the window turns it into guidance for that machine. `gh`'s own
     output never leaves the daemon.
   - **Older daemons.** One without `schedules/1`, or that does not know
     `pull_requests.get`, asks for an update.

After phase 3, `MachineWorkspaceView` serves only the hosted-service route.

**Phase 3, as implemented.** The first slice moves the Explorer and the editor.
This Mac's windows and Lite keep `QFileSystemModel`, `QFile`, `QSaveFile` and
`QFileSystemWatcher` unchanged: the interface (`WorkspaceFileSystem`, core) is
used only where a window sets one, instead of wrapping the local path.

- **Explorer.** `ExplorerPanel` lists the machine through `WorkspaceFileTreeModel`
  and keeps New File, New Folder, inline Rename and Move to Trash, which go to the
  machine's trash. Copy, Cut, Paste, drag and drop, Open Containing Folder and
  View Git Diff are not offered there.
- **Editor.** `Document` reads and saves through it. A save sends the SHA-256 of
  what was read and fails as a conflict when the file changed on the machine,
  until the user chooses Overwrite in the change prompt. Save As asks for a path
  on the machine.
- **Waiting.** Read, save, create, rename and trash wait for the daemon (at most
  20 seconds) with user input held, so the save and close prompts keep their
  synchronous shape. A change that reaches the machine after that does not run
  ([decision](2026-12-26-file-change-sent-clock.md)).
- **Limits.** Files up to 16 MiB open and save. One request carries at most
  512 KiB, inside the 1 MiB frame; see "Large files travel in parts".
- **Search and Quick Open.** The Search panel and Spotlight take their files and
  matches from the machine's daemon (`search/1`). The daemon runs core's own
  listing and matching, so ignore rules, globs, case, whole word and regular
  expressions give the results they give on This Mac. These are operations of
  their own rather than part of `WorkspaceFileSystem`: one search answers in
  pages, stops at limits and can be cancelled. The daemon compares the worktree
  with its registered path, holds that folder open for the search and opens each
  file beneath it without following a symbolic link, so a worktree, folder or file
  replaced by a link is not searched. A file open in a tab is searched in the
  tab's text, on a worker of the window. Another folder, a new search or a lost connection drops what
  is still arriving; a lost connection also stops the worker, even after the last page, and leaves
  the results incomplete. An older daemon is reported as needing an update.
  When the folder shown belongs to a repository taken off the machine's list,
  Files, Source Control and Search return to the window's own repository, and an
  open Quick Open lists that one's files. When it was the last repository, the
  Explorer shows no folder, and the machine watches none for it.
- **Replace All.** A file open in a tab changes in the editor. Every other file is
  read and saved like an editor save, against the SHA-256 of what was read, so a
  file changed meanwhile, or one that outgrew the 16 MiB limit, is listed with the
  reason and left alone. Incomplete results, from a limit, an error or Cancel, keep the
  button off.
- **Go to Definition.** It looks a name up in the open file, then through the
  machine's search. The language server, the symbol index and file references
  read This Mac's disk and are not used.
- **Deferred.** A file's Git status stays for a later slice.

**Watch, as implemented.** The window tells the daemon what it shows: the folders
the Explorer has listed, the files its tabs hold and the checkout its Source
Control reads. The daemon watches those (inotify on Linux) and says what to read
again, never the content.

- **One set per connection.** `fs.watch` replaces the connection's whole set. The
  daemon drops it when the connection ends, so a closed window or a lost tunnel
  leaves nothing behind. Other connections see none of its notices.
- **Two tiers.** What the window shows is watched first. The checkout's Git
  directory, then its other folders that Git does not ignore, are watched for its
  Git status only.
- **Bursts.** Changes are reported once they pause for 200 ms, at the latest
  after one second, so a branch switch is a few notices, not thousands.
- **Limits.** inotify watches belong to the whole account. When they run out for
  the second tier, Git status falls back to Refresh and the shown folders and open
  files stay watched. When they run out for the first, the daemon releases all of
  the window's watches. Either way the window says so once, and Refresh works.
- **Place and text.** The Explorer keeps its selection, expansion and scroll
  position. A tab without unsaved text reads its file again and keeps its caret; a
  tab with unsaved text is left alone and meets the conflict check on save. An image
  tab reads its file again too, and keeps its picture when that fails. Images in the
  transcript are not watched.
- **Reconnect.** The window sends its set again, then reads everything it shows
  once, since notices sent meanwhile are lost. Watching first leaves no gap between
  the two. A request that gets no answer is sent again, and the read still follows it.
  macOS also reports changes made shortly before a folder was watched; a daemon there
  leaves those out, so they do not cause a second read.
- **Read, then watched.** A tab or folder opened later is read first. The daemon keeps
  what the entry looked like at that read and compares it when the watch arrives, so
  no delay between the two hides a change. This covers a file read in parts; a part
  read only to tell the file's type does not count.
- **The way to an entry.** The window names a path and does not ask again when something
  on that path is replaced. The daemon therefore keeps every folder and link on the way,
  and watches the folders that hold them from the checkout down. When one becomes a
  link, gets another target, or is moved, removed or made again, the entry is resolved
  again, followed to where it leads now and reported if that changed. What it led to
  before is let go. A target outside the checkouts is reported once and not watched;
  that also goes for an entry that left between its read and the first request for it.
- **Not followed.** Nothing above a checkout is watched, nor are folders outside it that
  a link passes through on its way back in: a change there shows after Refresh or the
  next request. Windows does not rename a folder while one below it is watched, so an
  open file there holds the folders above it in place.
- **No loop.** Reading does not write: `git status` runs with optional locks
  disabled. One Git refresh runs at a time, and any number of changes during it
  lead to one more.

**Phase 2, owner actions as implemented.** Three actions that worked only on This
Mac use the machine's daemon:

- **Discard Changes.** `git.discard` is an operation of its own instead of a wider
  `git.run` allowlist. It takes one file and the revision the owner was shown, so
  the daemon can refuse a file that changed since. `git.run` still refuses
  `restore --worktree`. A new file goes to the machine's Trash.
- **Worktrees.** `git.branches` and `git.worktree.add` feed the existing dialogs.
  The paired-device commands for the same job are sealed for Control v2 and are
  not reachable from the local socket. The Mac's record of worktrees owned by
  conversations is keyed by path, so a machine window does not write to it.
- **Removing a repository.** A machine window asks for `keep_worktrees`. On This
  Mac, removal also deletes clean linked worktrees; on a machine it changes only
  the list and FaifoCode's own conversations and teams. An older daemon ignores
  the option, so the window refuses when a preview still lists worktrees to
  delete. A removal confirmed while the machine is away is refused, not queued,
  because it deletes teams and conversations. Pins stay a This Mac feature,
  because they are saved by path.

### Large files travel in parts

A daemon that advertises `fs.parts/1` moves a file above 512 KiB in parts of
that size, up to 16 MiB in total.

- **Reading.** `fs.read_part` names an offset and the revision the first part
  reported. A file that changes between two parts fails the read instead of
  mixing two versions. The revision holds the file's identity, so a link that
  leads to another file by the next part counts as a change too.
- **Writing.** `fs.write_begin` and `fs.write_part` collect the bytes in the
  daemon's memory. `fs.write_commit` checks the size, the SHA-256 of the whole
  content and the expected revision, then replaces the file atomically. Until
  then nothing is on the disk, so `fs.write_abort`, a lost connection or an
  upload idle for two minutes leaves the old file as it was. The daemon holds
  at most four uploads. A link that leads to another file by the commit fails
  the save.
- **Older daemons.** Without the feature the limit stays 512 KiB, and the
  message says to update FaifoEngine on that machine.

The parts have the same owner-only rule as the rest of `fs.*`.

### Images, links and diffs name the machine's files

A path in a machine's transcript is text about that machine. This computer may
hold a different file at the same path, so nothing resolves such a path here.

- **Files.** An image in the Explorer opens in the image view from the bytes
  `fs.*` returned. An SVG is drawn after its document type, processing
  instructions and references outside itself are removed; one that does not
  draw opens as text.
- **Links.** A file link opens the machine's file at its line and a diff link
  opens the machine's diff, or the file when it has no changes, as on This Mac.
  The target is compared as text with the machine's worktrees, and the daemon
  checks symlinks on its own disk. A link outside the worktrees, to a network
  location, to a folder, or to a file that is neither text nor an image is
  refused with the reason.
- **Transcript images.** Rows carry a `faifocode-machine-image:` source instead
  of a file URL. `MachineImages` reads each through `session.media.read` into an
  owner-only temporary folder: four reads at a time, bytes checked by decoding
  them. At most 300 are kept, counting those still loading; the least recently
  shown one makes room, and when all are on screen the next slot says so. While
  an image loads, or when it cannot be shown, the slot says why. Reads that
  failed for want of the connection start again when it returns.
- **Moved worktrees.** The daemon reads a relative path in the worktree the
  agent runs in now, and the history does not say which one an older path meant.
  Once a conversation has moved, a relative image is refused with that reason,
  as a relative link already is. A full path inside the current worktree is
  still read. The daemon names the worktree in a reply to `session.worktrees`.
  Until it does, an image given by a path waits; when the request fails or takes
  45 seconds, the slot says that the worktree is not known. The window asks again
  when the connection returns or the machine's repositories change, and every two
  seconds within those 45 when Git could not list the worktrees there. A move
  whose new worktree cannot be read also drops the old one, and the window asks
  for the new one in the same way. Answers may come in any order: only the
  refusal of the newest question decides whether the window asks again.
- **Markdown.** Images are rewritten to those cached files before the text is
  parsed. The parsed document is then checked, and a message that still names
  another image shows links instead.
- **Hosted service.** Its transcript uses the same read, which the host already
  answered for paired phones; no operation or permission is added. The hosted
  route does not name the worktree, so an image given by its full path shows a
  placeholder that says to connect over SSH.

### The new operations are for the owner only

`git.*`, `fs.*` and the watch events are accepted only on the daemon's local
socket. That includes the socket the user forwards over their own SSH access.
Control v2 rejects them, and the hosted service's explicit list of remote
operations does not change.

The SSH user already holds a shell on the account. These operations give them
the access that account has, not the filtered, read-only view a paired phone
gets through `workspace.files.*`:

- ignored files and credential paths are visible;
- writes are allowed.

Opening any of them to the hosted route needs its own decision. That route is
reached by holding a paired device, not by holding the account.

### Older daemons

A daemon advertises each phase's operations as a hello feature. On a machine
whose daemon lacks one, that surface is disabled with "Update FaifoEngine on
this machine." as the reason. Desktop never replaces a remote daemon on its own.
ADR 0124 covers a consented install.

## Consequences

- **Phase 1 (Chat).**
  - `CodexAppServer` and `AgentSessionManager` take an external `DaemonClient`.
  - `SshMachineBackend` exposes its client.
  - `MainWindow` takes its machine at construction.
  - The app keeps one window per SSH machine.
  - The This Mac path is unchanged.
- **Phases 2 and 3.** Each adds daemon operations and hello features, with
  daemon tests for the allowlist, path containment and revision checks. They
  update `docs/daemon-architecture.md` and `docs/ssh-transport.md`.
- **Documentation.** `docs/agent-workspace.md` "Remote machines" describes
  machine windows for SSH and `MachineWorkspaceView` for the hosted service.
- **Hosted-service parity.** The hosted service reaches parity only by
  carrying the same operations as encrypted commands. That work is separate and
  needs its own security review.

## Alternatives considered

- **Switch the current window in place.** Every per-window surface would need
  one state per machine and a swap on every pick: the agent session manager,
  open editors, Source Control, the Explorer and the terminals. That is a larger
  change to This Mac's composition, and the risk would land on the path most
  users take. A window per machine keeps a This Mac window exactly as it is.
- **Restyle `MachineWorkspaceView` to look like This Mac.** It is cheaper
  first, but a second implementation of the same UI drifts. It would still have
  no Editor or Git.
- **Read files over SFTP.**
  - It adds a second channel with its own failure modes and no watch events.
  - The hosted route cannot reuse it.
  - The daemon already owns worktree registration and the hardened Git
    environment, so file and Git access belongs there.
- **Run Desktop on the host and forward the display.** Rejected: it needs a
  display stack on a headless server, and the experience is poor.
