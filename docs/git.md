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
