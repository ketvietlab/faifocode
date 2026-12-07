# 0140: A team task's worktree lives until its work is merged

Status: accepted
Date: 2026-12-07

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
   fails (a provider without worktree switching, a busy conversation) is written to the task's
   history as "The reviewer's conversation was not moved to …" and the review is still sent;
   the message names the worktree.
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

## Consequences

- A pull request under review keeps its worktree, and fixes after a review land where the
  branch is checked out. The reviewer reads the same checkout the developer worked in.
- Merged work no longer fills the disk until someone opens the team page.
- A turn running in the worktree at the moment of the merge delays its removal until the next
  check after the turn ends.
- Ordinary, non-team conversations keep removing their pull request worktrees as before.

## Alternatives considered

- *A separate worktree for the reviewer*: doubles the disk use of every task under review and
  can drift from the branch the developer fixes.
- *Remove on merge only from the team page*: keeps ADR 0114 §10 as it was, but leaves the
  removal to the user for every task, which is what made agents remove worktrees early.
- *Remove when the pull request is closed without merging*: loses unmerged work that the
  leader may still decide to reopen or move to another pull request.
