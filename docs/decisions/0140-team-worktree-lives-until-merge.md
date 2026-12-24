# 0140: A team task's worktree lives until its work is merged

Status: accepted
Date: 2026-12-07

Amended on 2026-12-24: the leader cleans up after the merge, no agent and no background
removal. See [The leader cleans up](#the-leader-cleans-up-2026-12-24), which replaces decision 3
and 6 and the last paragraph of Decision.

Amends ADR 0114 §10 (nothing removed on its own) and builds on ADR 0118 (a task is done when
its pull request is merged).

## Context

Every team task has its own worktree (ADR 0114, open point 1). The response guidance that every
provider conversation gets told agents to remove the linked worktree of a pull request right
after opening it, and again after reviewing one. On a team, the developer followed that rule and
removed its task's worktree as soon as the pull request was open. The pull request was then
reviewed, and sent back with findings, without the worktree its fixes belong in. The reviewer
had no worktree of the task either: its conversation stayed where it was and read the diff the
review message carried.

The daemon itself never removed a worktree on its own: the team page offered the worktrees of
done tasks for the user to remove (ADR 0114 §10), so a merged task's worktree stayed on disk
until the user acted.

## Decision

1. **The worktree belongs to the task until its work is merged.** The response guidance keeps
   its cleanup rule for ordinary conversations and names the exception: a team task's worktree
   is kept after its pull request is opened and after it is reviewed, and FaifoCode removes it
   once the pull request is merged. The team instructions say the same to each role: the
   developer keeps it, the reviewer leaves it in place, and the leader removes no task worktree,
   also not after merging.
2. **The reviewer reviews in it.** The review message points the reviewer's conversation at the
   task's worktree (`point_at`, the switch of ADR 0111 an assignment already uses), the same way
   an assignment points the owner at it. No worktree is made for the reviewer. A switch that
   fails (a busy conversation) is written to the task's history as "The reviewer's
   conversation was not moved to …" and the review is still sent; the message names the
   worktree.
3. **The daemon removes it once the work is merged.** When a task becomes done with a `merged`
   entry (its pull request merged on the remote, ADR 0118 §1, or the integration branch
   containing its branch, ADR 0114), the daemon queues its worktree for removal as actor
   `daemon`. The removal waits while a conversation runs a turn in the folder or waits for an
   answer or approval there, and while a move of a member out of it is pending (T-90); it is
   asked again when such a move settles and at each pull request check of the team (a member's
   turn ends, a client reads the team, every 2 minutes). It then joins the team's cleanup run
   (T-23) and goes through every check a removal the user asks for has: the task is done, the
   folder is on disk and is not the main checkout, no conversation runs in it, no open task
   shares it, it has no uncommitted or untracked changes and hides none from the index, and none of
   its commits is missing from a remote branch; `git worktree remove` without force, then
   `git worktree prune`. A refused worktree is kept, named with its reason in the cleanup
   summary, and still offered on the team page. An idle conversation left in the folder is
   moved to the main checkout as before. The `worktree_removed` history entry has actor
   `daemon` and says "FaifoCode removed the worktree … : the task's work is merged." The
   task's branch and commits stay.
4. **A pull request closed without merging keeps the worktree.** The task stays where it is
   (ADR 0118 §2: the leader decides), with its worktree, so the work can be reopened or
   continued in a new pull request. A task the leader closes by hand (`team_task_close`) is
   done with a `closed` entry and is not removed automatically either: its work may not be
   merged anywhere, so its worktree is offered on the team page for the user to remove.
5. **Shared folders.** A done task's worktree that an open task also works in is refused for
   every removal, the user's included, with "<task> also works in <path> and is not done."
   Team deletion with worktrees already refused it (T-10).
6. **Restart.** What waits for removal is held in memory. A daemon that restarts forgets it;
   those worktrees stay offered on the team page.

Agents still have no tool to remove a worktree, and `team.worktree.remove` and
`team.worktree.cleanup` still answer only the user; the `daemon` actor is used inside the
coordinator and is not reachable from a request.

## Verified PR cleanup amendment

ADR 0134 supplies the trigger after the Engine checks the accepted head, source branch,
repository origin and configured integration target. Polling and other PR signals can ask
the Engine to verify, and carry no cleanup authority. The verified PR record and cleanup
intent commit together. Git-only completion still uses the existing daemon queue. A closed
PR, intentional completion override and incomplete merge evidence do not admit a job.

The intent pins the task's checkout path, Git registration, source head, origin and merge.
The daemon performs and records the removal through Git; the task shows the last state and
reason in its details payload. Until 2026-12-24 a read-only agent turn on the task owner's
provider ran before each removal. It decided nothing, and where it could not run (provider
signed out, no read-only mode, no quota) the worktree stayed. It is gone, with its model
choice, attempts and backoffs.

A Git dispatch interrupted by a daemon restart is reconciled using its saved worktree
registration. Failed cleanup journal writes use a daemon-local budget of three retries with
250 ms, 500 ms and 1 s delays. Exhaustion preserves the last recorded state until restart. A
dispatch write must succeed before Git runs. A successful Git receipt is retried directly
while the daemon lives, leaving Git reconciliation to restart.
The Git worker reads the checked-out branch, checks the origin, then confirms the
branch and actual HEAD from the current Git worktree registration. Before dispatch,
it checks the checkout identity and running processes and compares the Git ref and
configuration files across the final probes. If a checkout disappears before dispatch
or during the last retry, the saved registration can still be reconciled through the
scoped missing-checkout path.

The origin check includes declared Git include files even when they are empty or
missing. Older Git versions use scoped config reads to locate the system config and
the standard home and XDG paths for global config. A scoped read can identify a
missing system file but may leave the path of an empty system file unknown.
Conditional includes and config sources the worker cannot verify keep the checkout
for manual inspection.

After a verified squash or rebase, the remote source ref can disappear. Automatic PR
cleanup can remove its linked checkout while the original accepted source branch
still retains the exact accepted commit locally. Git-only and manual cleanup still
require the normal remote-ref check. No cleanup path deletes the branch. For
interrupted removal, a missing path is reconciled against the exact registered checkout
and branch. A matching stale entry is removed by its path without force. This recovery
does not run a broad prune.

## The leader cleans up (2026-12-24)

**Why.** The daemon removed a worktree by itself after the merge, and gave up after three
attempts. On one computer 152 of about 380 worktrees stayed that way because a process stood in
them; when that was looked into, only 12 still had one. Most of those processes were the daemon's own
idle provider processes. Worktrees were also not all that stayed: builds, clones, simulators and
browser profiles that members made elsewhere had no owner anybody could name. The leader knows
what its members did, and members can say where. So the leader decides when to clean up, and the
daemon checks and removes.

1. **One command.** `team_task_cleanup` takes task ids (up to 200) or `all_merged`. Only the
   leader may call it. It takes no path and has no force. Every check runs again on every call,
   and there is no limit on calls. It answers within about 20 seconds with what was removed, what
   was kept and why with the next step, and what is still pending; calling again with a pending
   task gives its outcome. One removal runs at a time, off the event loop.
2. **States.** A verified merge records `ready`; the call moves it to `removing`, then to
   `removed` or `kept`, and a kept one can be asked for again. Records of an older daemon in the
   states `queued` and `agent` are read as `ready`.
3. **Reminder, never a removal.** The merge notice tells the leader. After that, a line in a
   digest that is sent anyway names what is left, at most three times for a task. A finished
   team is not woken.
4. **Idle provider processes.** Before the process check the daemon closes the Codex and ACP
   processes it started that are idle in the folder. A conversation that runs or prepares a turn,
   or waits for the user, is left alone and keeps the folder. The next turn continues the same
   thread. Codex is asked for background commands first: one that runs, or a Codex too old to
   answer, keeps the folder. ACP providers have no such question, so their idle process is closed
   and whatever still stands in the folder afterwards keeps it. No process that the daemon did
   not start is stopped.
5. **Who holds it.** A kept folder names the process and its PID, never its arguments, on macOS
   and Linux. Windows gives no list of the processes in a folder: there the worktree check
   is skipped, as before this change, and `git worktree remove` decides.
   A worktree with another folder or disk mounted in it stays, also for the user's button: `git
   worktree remove` would delete what is in the mount. Windows has no such check.
6. **The user's button stays** on the team page, for worktrees only.
7. **Merges without a record.** A task merged before the daemon kept these records gets one when
   its history proves the merge. What Git has to say about all of them is read once, off the
   event loop, and the records are saved together. That time counts towards the 20 seconds.

### Workplaces

A task keeps a list of the places its members used: `machine`, `path`, `kind` (`checkout`,
`build`, `cache`, `log`, `temp`, `simulator`, `app`), who reported it, `shared`, and what came of
its cleanup. Members report with `team_task_places` and confirm the list at handoff; the leader's
answer names those who did not. The list stays in the team's data and is never written to the
repository or a pull request.

The daemon makes two of the places itself: `<parent of the repository>/.faifocode-tasks/<name>`
for builds, clones and downloads, and `<name>-logs`. `<name>` is `<label>-team<id>-t<n>`, where the
label is six random characters each daemon keeps in its journal. They are on the repository's
disk, only the account can read them, and the assignment, the review request and `team_tasks`
name them. Codex and Claude may write to them wherever they may write to the worktree. Each turn
checks volume id, file number and marker first: a link or another folder put at the path gives no
access, and the next step of the task makes the folder again or says why it cannot. No folder is
made when the repository's parent is inside another repository, or when it cannot be written; the
task goes on and says so.

`team_task_cleanup` removes the places on the daemon's computer too, each when all of this holds:

| | |
|---|---|
| It is the task's | The daemon's folder: volume id, file number and the marker inside are those recorded. Elsewhere: the name starts with `<name>-`, or it is inside the daemon's folder. A member's report proves nothing. |
| It is a plain folder | Owned by the account, no link, no mount point in or at it (on Linux also by `/proc/self/mountinfo`, as a folder of the same disk mounted there has the same device number), not the home folder, FaifoCode's data, an installed app, the repository or inside another one. |
| Nobody uses it | No open task works there, it holds no place that any task reported as shared, no conversation or managed job runs there, no process of the account has its working directory, an open file or its program in it. |
| It holds no work | Every repository in it is clean, has no stash, and has every commit on a remote branch or in the merged head. A mirror has no remote branches, so its origin is asked; one that does not answer keeps it. A pull request's ref (`refs/pull/*`) counts as saved only when the origin still has that very commit. |
| Logs are old | 14 days after the merge (`logRetentionDays`); an empty log folder goes at once. |

A check that fails or gives no answer keeps the place. The folder is renamed to `.trash-<id>`
beside itself, the id recorded first, processes are checked once more, and it is deleted without
following links. After an interruption the next call continues with exactly that name.

The disk is recognized by its volume id, never by its device number, which changes when it is
mounted again. A path that is missing while another disk answers for it counts as not mounted,
not as removed.

Simulators go through `simctl delete <UDID>` only, when shut down and named after the task, and
when no open task lists them and nobody reported them as shared. Their folder may be a link to another disk: without that disk, or without a complete list, they stay.

Shared places, places on another machine and anything whose owner is unclear are listed with a
reason, also when they were reported after the worktree was removed. `all_merged` leaves out a
task of which only shared places are left. A folder that holds a shared place stays with it, and so does a worktree the leader asks
for; a folder inside a shared one goes only by its own name or marker. The answer gives each volume's free space before and after. It adds up no folder sizes:
APFS clones and hard links make such a sum wrong.

On another machine the daemon looks at nothing, but it compares what tasks reported there, by name.
A place is given to the leader to remove only when it is not shared, holds no shared place and no
open task reported it, a folder in it or a folder around it.

### Limits

- Windows: nothing outside worktrees is made or removed, as nobody can say who uses it.
- ACP providers (Cursor, Copilot, Antigravity) have no way to be given another folder to write
  to. In ask mode they ask for each write to the task's folder.
- Claude in ask mode edits files there freely, but asks for its commands as it does elsewhere.
- What tools keep in the system's temporary folder, shared caches, Xcode's default DerivedData and
  its test devices are not cleaned. The guidance asks for `-derivedDataPath` inside the task's
  folder.
- Folders made before this change carry no name of a task and are kept.
- In a container, or on another file system whose disk has no UUID there, the volume id can change
  with the device. The folder is then no longer recognized, and kept.
- Deleting a team leaves its tasks' folders in `.faifocode-tasks`.

## Consequences

- A pull request under review keeps its worktree, and fixes after a review land where the
  branch is checked out. The reviewer reads the same checkout the developer worked in.
- Merged work leaves the disk when the leader cleans up. While a leader cannot run (team paused,
  no quota) it stays, and the user can remove worktrees on the team page.
- A turn running in the worktree keeps it; the leader calls again once the turn has ended.
- Ordinary, non-team conversations keep removing their pull request worktrees as before.

## Alternatives considered

- *Keep the daemon removing on its own, with more attempts*: it cannot know about places nobody
  reported, and a removal nobody asked for is harder to explain when it goes wrong.
- *Let the leader run `git worktree remove` and `rm`*: none of the checks above would hold.
- *Tell members to use the system's temporary folder*: it is often on a small disk, and nothing in
  it says whose it is.
- *A separate worktree for the reviewer*: doubles the disk use of every task under review and
  can drift from the branch the developer fixes.
- *Remove on merge only from the team page*: keeps ADR 0114 §10 as it was, but leaves the
  removal to the user for every task, which is what made agents remove worktrees early.
- *Remove when the pull request is closed without merging*: loses unmerged work that the
  leader may still decide to reopen or move to another pull request.
