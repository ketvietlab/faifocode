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
content, stage, unstage, and commit of the existing index. Linked worktree
lifecycle uses the machine's existing worktree operations. SSH does not expose
Discard Changes through GitService. Machine diffs show the patch for Markdown
files. File opens use the machine's file transport.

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

The daemon runs at most four of these commands at once, for all windows together.
A refresh sends two (status and the linked worktree list), so two refreshes that
overlap, in one window or in two, take all four. Further commands wait for a turn
(`OwnerWorkspaceGitQueue`):

- **Order.** Commands start in the order they arrived. Stage, unstage and commit
  run one at a time in a checkout, however its path is written, and commands sent
  after one of them wait until it is done. A change does not wait for status or diff
  commands already running.
- **Limits.** Up to 64 commands wait. `timeout_ms` in the request says how long the
  client still listens (30 seconds from the desktop, less the time spent
  connecting; 20 when absent, as older apps do). A command waits for at most 15
  seconds and never into the last 16 seconds of that time, which its own budget
  and the answer need. After that, or when the queue is full, the answer is
  `git_busy`. The desktop does not send a command whose time is already up.
- **Time to run.** A running command is stopped a second before the client stops
  listening, or after its own 15 seconds if that is sooner, and the answer is
  `git_timeout`. The daemon looks up the checkout and its filters before each
  command. Stage, unstage and commit start only if 5 seconds are left after that,
  because stopping one halfway can leave Git's index lock behind. If less is left,
  or if any command arrives with a second or less, the answer is `git_expired`.
- **Never run later.** A command answered with `git_busy` or `git_expired` has not
  run and will not. When a connection closes, its waiting commands are dropped; those
  the same client sent on a newer connection are not. The desktop does not send
  dropped commands again. When the daemon stops, it drops all waiting commands and
  lets the running ones finish. The outcome of a command that was running when the
  connection closed is unknown to the client, which asks the user to check.

When the status after a change made in Source Control cannot be read, on this
computer or on a machine, Source Control tries again after 1, 2 and 4 seconds. No
try starts once a minute has passed since the change. A refresh for another reason,
such as a change notice, ends the tries when it succeeds. It does not use one up
when it fails, and does not put the next one off. After the last try, or when a
minute passes without an answer, the panel says that the files may be out of date,
until a refresh succeeds or another folder opens. A failed refresh that follows no
change is not tried again.

Source Control refreshes after owner Git changes, saves from the machine editor,
and agent activity. Use Refresh Status for changes made in an external shell.
