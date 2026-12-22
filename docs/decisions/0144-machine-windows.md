# 0144: A Linux machine reached over SSH opens in its own window with the full workbench

Status: accepted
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
4. **Terminal (later).** A pseudo-terminal on the host needs its own daemon
   operations and decision. Until then the Terminal is disabled in a machine
   window.
   Decided in [A Linux machine's terminal runs in its daemon](2026-12-22-linux-machine-terminal.md).

5. **Schedules and Pull requests.**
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
  synchronous shape.
- **Limits.** Files up to 16 MiB open and save. One request carries at most
  512 KiB, inside the 1 MiB frame; see "Large files travel in parts".
- **Deferred.** Watch, Search, Quick Open and a file's Git status stay for a
  later slice. Until watch exists, the Explorer lists again
  after the window's own operations and on Refresh, and a file changed on the
  machine is noticed when the editor checks it on focus or save.

### Large files travel in parts

A daemon that advertises `fs.parts/1` moves a file above 512 KiB in parts of
that size, up to 16 MiB in total.

- **Reading.** `fs.read_part` names an offset and the revision the first part
  reported. A file that changes between two parts fails the read instead of
  mixing two versions.
- **Writing.** `fs.write_begin` and `fs.write_part` collect the bytes in the
  daemon's memory. `fs.write_commit` checks the size, the SHA-256 of the whole
  content and the expected revision, then replaces the file atomically. Until
  then nothing is on the disk, so `fs.write_abort`, a lost connection or an
  upload idle for two minutes leaves the old file as it was. The daemon holds
  at most four uploads.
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
  when the connection returns or the machine's repositories change. A move whose
  new worktree cannot be read also drops the old one.
- **Markdown.** Images are rewritten to those cached files before the text is
  parsed. The parsed document is then checked, and a message that still names
  another image shows links instead.
- **Hosted service.** Its transcript uses the same read, which the host already
  answered for paired phones; no operation or permission is added. The hosted
  route does not name the worktree, so an image given by its full path shows a
  placeholder that says to connect over SSH.

### The new operations are for the owner only

`git.run`, `fs.*` and the watch events are accepted only on the daemon's local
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
