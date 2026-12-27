# Git integration

The shared Git service shows repository status, separates staged and working-tree
changes, and opens a diff scoped to the selected group. Source Control can stage
and unstage individual files and commit the existing index. The Agent Workspace
can create and remove linked worktrees. Use the terminal for branch checkout,
discarding working-tree changes, rebases, and remote operations.

## Commands

- `Source Control` opens with `Ctrl/Cmd+Shift+G`. Its `Staged Changes` group shows
  the index diff, while `Changes` shows only unstaged and untracked content.
- Selecting a file in Source Control opens its group-specific diff as a reusable
  editor tab. The inline view has old/new gutters, styled hunk headers, semantic
  added/removed line colors, and change counts instead of exposing raw patch
  metadata. Activating the Source Control row opens files that still exist.
- `View Current File Diff` is available from the Git menu and Explorer context
  menu. It compares tracked files against `HEAD` and shows untracked files as
  additions.
- A Source Control row's context menu offers `Stage File` in Changes and
  `Unstage File` in Staged Changes. `Commit Staged` uses the message and the
  existing index. Git action failures appear in Source Control.
- `Refresh Status` asks Git for a fresh snapshot.
- `Switch Worktree` lists linked worktrees and opens the selected directory as
  the current workspace.
- `Create Worktree` in Agent Workspace asks for a branch name and a base branch.
  The base selector loads local and remote-tracking refs asynchronously without
  fetching, defaults to the current local branch, and offers HEAD for detached
  worktrees. Git receives the selected full ref as the explicit start point.
  For a branch
  such as `feature/agent-ui`, it derives a sibling directory named
  `<repository>-feature-agent-ui`, runs `git worktree add -b`, and switches to it
  after Git succeeds.
- Right-click a worktree in Agent Workspace to delete it after confirmation.
  Only inactive linked worktrees without a running agent are eligible. The
  branch is retained; Git refuses dirty or locked worktrees unless conversation
  deletion explicitly requests a forced remove. Conversation deletion applies
  the same checks: a worktree with an unsaved editor or a running agent is kept
  and listed afterwards. Choosing the forced remove shows that uncommitted and
  untracked files are lost, and the button changes to "Delete and Discard
  Changes".
- New conversation picks an existing Base worktree or creates a linked
  worktree from that checkout by entering a branch name. Conversation-owned
  worktrees are recorded in desktop SQLite when that create succeeds and when
  a turn completes with new Git worktrees. The composer bar and
  conversation-delete cleanup use that map, not a transcript scan. See
  [ADR 0010](decisions/0010-conversation-owned-worktrees.md).

Switching worktrees does not run checkout or modify files. Open tabs remain open,
so unsaved work is not discarded. FaifoCode remembers the most recently active
relative file for each worktree during the current app session; on first visit it
tries the same relative file that was active in the previous worktree.

## Implementation notes

The integration uses the installed `git` executable rather than embedding a Git
library. Commands run asynchronously with shell expansion disabled, pagination
disabled, and optional repository locks disabled. Status uses porcelain v2 with
NUL-separated records, and worktree discovery uses the porcelain worktree format.
Status, diff, staging, and commit commands pin the selected checkout's worktree
and Git directory. Inherited Git environment overrides cannot redirect these
commands to another checkout or its index. Command output and execution time
are bounded. Submodule diffs use Git's short gitlink format.

Status refreshes on its own when Git runs outside FaifoCode, for example in the
integrated terminal or in an agent. The service watches the repository's git
directory (index and `HEAD` replacements) and its `logs/HEAD` reflog, and
debounces changes into one refresh. Its own `git status` runs with optional
locks disabled, so it doesn't write the index and trigger itself. The Source
Control list keeps the selected file and the scroll position across refreshes.
Desktop also refreshes the displayed execution checkout on new or updated agent
tool activity, so an edit can appear during a turn without staging or committing.

Only the newest diff request is answered. Replies to an older request, or to a
request made before a workspace switch, are dropped, so a slow diff can't
replace the one the user asked for last. Routine diff errors, such as a file
outside the repository or Git's own error message, appear in the status bar
instead of a dialog.

## Looking at a repository runs none of its programs

A repository's own Git configuration can name programs for Git to run. Opening a repository,
refreshing its status and showing a diff happen without the user asking for a Git command, so
these commands start none of them. The rule is in `core/src/core/GitInspection.h`, which the
desktop, FaifoText, FaifoTerm and FaifoEngine share. FaifoEngine's workspace files, which phones
and other computers read, build on it and are stricter.

| Program | When FaifoCode only looks |
| --- | --- |
| File monitor (`core.fsmonitor`) and hooks | Off |
| External diff and text conversion (`textconv`) | Off, also the user's own |
| Filters the repository's own configuration defines | Off |
| Filters from the user's or system configuration, such as Git LFS | Run |
| Anything inside a submodule | Not looked at |
| Downloads for a partial clone | None in Source Control, FaifoTerm, workspace files and worktree setup |

If the repository's own configuration extends Git LFS with programs (`lfs.extension.*`), or Git is
older than 2.26 and cannot say where a filter is defined, the user's filters are off as well. When
a filter has a name that Git's command line cannot override, the command is not run and Source
Control says so.

What you see differently:

- A submodule shows as changed only when it is at another commit. For uncommitted work inside it,
  open the submodule itself or use the terminal.
- A diff shows the file's stored text, not what a `textconv` program would print. Files such as
  images or office documents show as binary.
- In a repository with filters of its own, Source Control compares files as they are on disk. It
  can list a file as modified although nobody edited it, above all in a worktree that was just
  created. `git status` in the terminal gives Git's own answer.
- In a partial clone, a view that needs contents this computer does not have shows an error that
  says so. Run `git status` or `git diff` in the terminal to let Git download them, then refresh.

What the user asks for is not affected: staging, committing, discarding, creating and removing
worktrees and every command in the terminal run the repository's hooks and filters as before. On a
Linux machine over SSH, the stricter rules in
[Linux machine windows over SSH](#linux-machine-windows-over-ssh) apply to those too.

Two checks keep the repository's own filters, because the answer would be wrong without them. The
other programs stay off:

- **Is a worktree clean?** (`KeptForCleanCheck`) Before FaifoCode reuses, hands to review, switches
  or removes a worktree, or removes a folder a finished task used, it asks Git whether anything is
  uncommitted. Without the filters, a fresh checkout would count as changed. This check also counts
  uncommitted work inside submodules, so the filters of a submodule can run as well.
- **What does a reviewer get to see?** (`KeptForReviewSnapshot`) The snapshot of a worktree for an
  automatic review stores its files the way `git add` does. Without the filters it would write
  unfiltered contents into the repository. In a repository that encrypts files with a filter, the
  reviewer therefore gets the encrypted form in the diff, often as binary, and has to read the
  files in the worktree.

Teams may also fetch: `git fetch` and `git ls-remote` for a team use the repository's SSH command
and credential helper, and a team's diff may download what a partial clone lacks.

## FaifoTerm tabs

A FaifoTerm tab in a Git repository shows `repository · branch`, followed by the folder name in
parentheses for a linked worktree, and a dot when there are uncommitted changes. A detached `HEAD`
shows its short commit instead of a branch. The tooltip has the full path. A tab outside any
repository keeps its folder's name. Long names are shortened in the middle until the label fits a
fixed width, because branches often differ only at their end. While the shell is on another computer, over `ssh` for example, the tab shows the shell's
own title and asks Git nothing.

A title the user gave the tab in the [Inspector](../core/docs/settings.md#titles-and-the-inspector)
always wins, and so do the parts picked under **Show in the tab title** once they differ from the
default. The dot goes with the label it belongs to. Clearing the title and going back to the default
parts brings the label back at once. A shell that ended shows how it ended.

Moving inside a checkout keeps the label until Git answers, also when the shell reached the checkout
through a symbolic link. Leaving the checkout shows the shell's title at once.

A split tab is named after its focused pane, and its menu acts on that pane's folder. What is known
is kept for every pane, so moving between panes asks Git nothing.

`New Tab in Worktree` lists the worktrees of the current tab's repository and opens a shell in the
chosen one. It changes no checkout. The tab's context menu also has `Copy Path` and
`Reveal in Finder`.

`GitLocationReader` answers where a folder is. It is separate from `GitService`, which serves one
open workspace and watches it:

- A tab asks when its folder changes and when a command finishes in it. Nothing repeats and there
  is no file watcher, so an idle tab costs nothing, and changes made by another program appear after
  the tab's next command. Both signals come from the shell's marks
  ([ADR](decisions/2026-12-22-terminal-shell-integration.md)); in a shell without them, the label
  stays with the folder the tab was opened in.
- A new folder is asked about at once, and so is the first command after ten seconds without one.
  When more commands follow, the next question waits until 2 seconds after the last answer, then 4, 8
  and at most 10 seconds (`LocationPace`). In a slow repository the wait is at least ten times what
  the last question took, with the same limit. The commands of that time share one question, asked
  after them by a one-shot timer. So while many commands run, the branch and the dot can be up to 10
  seconds late, plus the time Git needs to answer. A command that finishes while Git is still
  answering an earlier question also waits for that answer first.
- Each question finds the checkout again with `rev-parse`. Remembering it would save a process, but
  a new repository inside the checkout, or another one in a worktree's place, would go unnoticed.
- The folder is touched only in the reader's own thread and in the `git` processes it starts there.
  A slow, broken or vanished repository delays the label, never typing. Each command has a time
  limit, a new folder replaces the question about the old one, and repeated questions about one
  folder collapse into a single later one.
- A shell can enter a repository that nobody chose to trust, so the reader follows
  [the rule above](#looking-at-a-repository-runs-none-of-its-programs) too. A file that needs a
  filter the rule turns off can count as changed.
- When Git finds the checkout but cannot read its status, the tab shows the repository without a
  branch or a dot, and the tooltip says so.
- Without Git, tabs keep their folder names. On macOS the reader checks for the command line tools
  before it runs `/usr/bin/git`, so changing folders never opens the system's offer to install them.

## Linux machine windows over SSH

The desktop sends GitService commands over the SSH-forwarded owner socket when
hello advertises `git/1`. An older daemon needs a user-managed update. The hosted
Control v2 operation list still exposes the filtered `workspace.files.*` and
existing worktree operations to paired clients.

`git.run` accepts a registered absolute checkout `path` and an `arguments`
array. Discovery reports that checkout's root and absolute Git directory. Later
commands use GitService's pinned repository arguments, which the daemon checks
against its own discovery. Repository paths use Linux filesystem semantics.
File arguments are single repository-relative literal pathspecs (or two for a
rename), with a separate no-index diff form for untracked files. The supported
forms are discovery, status, linked worktree listing, file diff, staged base
content, stage, unstage, and commit of the existing index. No form restores the
working tree: `restore --worktree` stays refused, and Discard Changes has its own
operation below. Machine diffs show the patch for Markdown files. File opens use
the machine's file transport.

Completed Git commands return `exit_code`, `stdout_base64`, and `stderr_base64`.
Base64 preserves porcelain NULs and staged content bytes. An untracked diff may
exit 1 to report differences. Transport, validation, timeout and output-limit
failures return operation errors. Commands execute without a shell, with Git
hooks, signing, filter execution, external diff and text conversion disabled.
Stage fails without changing the index if a selected file needs a required
clean filter (for example Git LFS). Commands
that exceed the IPC budget fail instead of returning a partial snapshot or patch.
The daemon caps combined output at 512 KiB and uses a 15-second execution budget,
or less when the client stops listening sooner (see Limits below).

The daemon runs at most four `git.*` operations at once, for all windows together.
A refresh sends two (status and the linked worktree list), so two refreshes that
overlap, in one window or in two, take all four. Further commands wait for a turn
(`OwnerWorkspaceGitQueue`):

- **Order.** Commands start in the order they arrived. Stage, unstage, commit and
  discard run one at a time in a checkout, however its path is written, and commands sent
  after one of them wait until it is done. A change does not wait for status or diff
  commands already running. A new worktree takes its turn like a change, in the checkout
  that has its base branch out, but holds it only until it has read the commit to start
  from. A commit sent after it is therefore not in the new worktree. When
  `branch.autoSetupMerge` is `always` or `inherit`, Git needs a local base by name, so
  the hold lasts until the worktree is written.
- **Finding the base's checkout.** Which checkout has the base branch out is read from
  the repository's worktree entries, on a worker thread and in one of the four slots.
  The new worktree keeps its place in line meanwhile. Until the checkout is known, no
  change sent later starts, in any checkout on the machine: telling which of them share
  the repository would take the same disk. Status, diffs and branch lists go on, except
  behind a change to their own checkout. Reading the entries normally takes
  milliseconds. If it takes 10 seconds, or the new worktree's time to wait ends first,
  the answer is `git_expired`, nothing is created and the changes behind it go on. The
  cost shows on a disk that hangs: a commit in another repository then waits up to 10
  seconds. The desktop leaves a commit 14 seconds to wait. An app that sends no
  `timeout_ms` leaves it 4, so its commit is answered `git_busy` and does not run. When
  its turn comes, the daemon looks at the named checkout again. If it is gone or belongs
  to another repository by then, the answer is `invalid_worktree`.
- **A disk that hangs.** Such a read cannot be stopped. It keeps its slot until the disk
  answers, also after its command was refused, and the daemon waits for it when it stops.
  Four of them hold up all `git.*` operations, but not the daemon's other work. The
  worktree list the daemon keeps for paired phones is still read on its event loop.
- **Limits.** Up to 64 commands wait. `timeout_ms` in the request says how long the
  client still listens (30 seconds from the desktop, less the time spent
  connecting; 20 when absent, as older apps do). A command waits for at most 15
  seconds and never into the last 16 seconds of that time, which its own budget
  and the answer need. After that, or when the queue is full, the answer is
  `git_busy`. The desktop does not send a command whose time is already up.
- **Time spent unread.** The daemon leaves a window's requests aside while about 1 MiB
  of answers waits for that window, sent or kept back (Large answers). Meanwhile it
  answers only open terminals, such as their Ctrl-C ("A client that reads slowly" in
  docs/daemon-architecture.md). The client's time runs from when a command reached
  the machine, not from when its turn came, for every `git.*` operation and also without
  `timeout_ms`. While requests lie unread, the daemon checks the connection every half
  second. A command counts from the last check that found nothing on its way, so a busy
  daemon does not make it younger. When about 1 MiB of requests lies unread, more can
  wait with the sender: what follows counts from before that point, until nothing has
  arrived for half a second or the connection has had room for five seconds. The same
  holds after a check that came late. Such a command can be refused early but does not
  run late, unless what the sender held back needs more than those five seconds to
  arrive; from then on that is time on its way.
- **Time on its way.** With `git.sent_clock/1`, a command says when it left the window by
  the daemon's own clock, which the window knows from `clock_ms` in the daemon's answers
  (`docs/decisions/2026-12-25-git-sent-clock.md`). The client's time then runs from there.
  When the connection stands still and moves again after the window gave up, the command
  is answered `git_expired` and does not run. The window's estimate of that clock is
  never ahead, so a command can be refused early but does not run late.
- **Time asleep.** A command that waits, for its turn or for its checkout to be found,
  also loses the time the machine sleeps. If its time to wait has passed when the
  machine wakes, it does not start.
- **Time to run.** A running command is stopped a second before the client stops
  listening, or after its own 15 seconds if that is sooner, and the answer is
  `git_timeout`. The daemon looks up the checkout and its filters before each
  command. Stage, unstage, commit and discard start only if 5 seconds are left after that,
  because stopping one halfway can leave Git's index lock behind. If less is left,
  or if any command arrives with a second or less, the answer is `git_expired`.
- **New worktrees.** `git worktree add` has 30 seconds of its own instead of 15,
  and the desktop listens for 60. The daemon keeps 34 seconds free for it. When its
  turn, another worktree being added, or a fetch or other change the daemon itself
  makes in the same repository leaves less than that, the answer is `git_expired` and
  nothing is created. So Git is never still writing a worktree that the window has
  reported as failed. The base branch is recorded afterwards in the time that remains;
  without it, the worktree's setup is read from the default branch.
- **Never run later.** A command answered with `git_busy` or `git_expired` has not
  run and will not. When a connection closes, its waiting commands are dropped; those
  the same client sent on a newer connection are not. The desktop does not send
  dropped commands again. When the daemon stops, it drops all waiting commands and
  lets the running ones finish. Commands still unread when their connection closes do
  not run either. The outcome of a command that was running when the connection closed
  is unknown to the client, which asks the user to check.
- **No answer in time.** A command can finish while its answer waits on a slow
  connection. The window then says that the command may have run, or may still run.
  Source Control reads the status again, and a commit message stays in its field.
- **Not covered.** If the app or the daemon is older than `git.sent_clock/1`, the daemon
  cannot see how long a command was on its way: one that arrives after the window gave
  up on it can still run. The same can happen when a virtual machine is paused and its
  clock with it. A command that has started goes on after the machine wakes, also a new
  worktree that then waits for another change in its repository. Saving, creating,
  renaming and deleting files (`fs.*`) follow the same rule
  (`docs/decisions/2026-12-26-file-change-sent-clock.md`).

- **Large answers.** Several diffs can be ready before a window on a slow link has
  read the first. The daemon keeps a finished answer back until at most 192 KiB sent
  earlier is unread, as it does for search pages and for Atlas
  (`docs/decisions/2026-12-22-linux-machine-atlas.md`), instead of taking it for a
  client that stopped reading. Beside a diff of the largest size, 512 KiB, there is
  still room for the largest event. While answers wait,
  terminals may add up to 64 KiB before each of them. Smaller answers and files are
  sent at once; when more than a frame of them has passed, one that waits is sent
  among them. At most 32 answers, of Git, search and Atlas together, are kept for one
  connection; one more closes it.
- **One diff after another.** Going down the list of changes asks for a diff of each file.
  A machine window has at most two of them on their way. Of the others it asks only for
  the newest, once one of the two has been answered or has failed.
- **A diff and a lost connection.** A diff that had not arrived when the connection was
  lost is asked for once more after the machine is back and its status has been read. The
  status bar says so meanwhile. The window forgets it when the user has moved to another
  tab, screen, conversation or checkout, and reports an error when the connection is lost
  a second time or the repository cannot be read.

When the status after a change made in Source Control cannot be read, on this
computer or on a machine, Source Control tries again after 1, 2 and 4 seconds. No
try starts once a minute has passed since the change. A refresh for another reason,
such as a change notice, ends the tries when it succeeds. It does not use one up
when it fails, and does not put the next one off. After the last try, or when a
minute passes without an answer, the panel says that the files may be out of date,
until a refresh succeeds or another folder opens. A failed refresh that follows no
change is not tried again.

Source Control refreshes after owner Git changes, saves from the machine editor,
agent activity, and changes made by anything else on the machine, such as a shell:
the daemon watches the checkout's folders that Git does not ignore and its Git
directory (`fs.watch/1`, `docs/daemon-architecture.md`). Status is read when the
window connects and once more when that watch is in place. Only one refresh runs
at a time; changes during it lead to one more. When the machine has no inotify
watches left, or its daemon is older, use Refresh Status.

The operations below are for the machine's owner too. Control v2 answers
`forbidden` to each of them. A window whose daemon lacks the feature says
"Update FaifoEngine on this machine."

### Discard Changes (`git.discard/1`)

`git.discard {path, file, revision}` drops one file's working tree change after
the same confirmation as on the Mac. A tracked file returns to its staged text.
A new file moves to the account's Trash on the machine. When the checkout is on
another disk whose top folder the account cannot write, the daemon copies the file
to the Trash in the account's home and then removes the original. If the client has
stopped listening by the time the copy is done, the original stays, the copy is
removed and the answer is `git_expired`.

- **Revision.** A successful `git.run` status reply ends with one header record,
  `# faifocode.revision <revision> <path>`, for each entry Discard accepts.
  Porcelain v2 readers skip headers they do not know. The window sends back the
  revision its menu was opened on. It covers the file on disk, whether Git tracks
  it, and the staged mode and object. The daemon refuses with `conflict` when the
  file was written, replaced, removed or restored since then, or when staging or
  unstaging changed what Discard would do. The check runs just before the change;
  a write or a staging in that last moment is not detected.
- **Scope.** `file` is one path relative to the registered checkout. Absolute
  paths, `..`, `.git` and folders reached through a link are refused, and the name
  always reaches Git as a literal pathspec after `--`.
- **Left to a terminal.** Unmerged entries, intent-to-add files, submodules and
  files with a `filter` attribute (for example Git LFS) are refused, because
  filters never run in these operations.

### Branches and new worktrees (`git.worktrees/1`)

`git.branches {path}` lists the local and remote branches of a registered
repository and the branch checked out at `path`. `git.worktree.add {path, branch,
base}` creates a worktree beside the main checkout from `HEAD` or a listed
`refs/heads/` or `refs/remotes/` ref, and registers it. New conversation, Create
worktree and the conversation's Repository & worktree picker use them, with the
machine's repositories. No branch, path or folder is read on the Mac, and deleting
a conversation never removes a worktree through the Mac's own records.

### Removing a repository from the machine's list

Remove repository in the sidebar uses the preview described in
[daemon architecture](daemon-architecture.md#permanent-deletion-propagation-and-provider-cleanup)
with `keep_worktrees`, so no repository file or worktree is deleted on the machine.
Its conversations and teams there are deleted, as the preview says. Add repository
with the same path restores it to the list. The Mac's own removed repositories and
pins, which are saved by path, are neither read nor changed.
