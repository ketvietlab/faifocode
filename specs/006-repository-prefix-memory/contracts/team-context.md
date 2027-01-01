# Returning to a task or review

## Existing behavior to preserve

One member conversation can own several native threads. The team wakes a
member with a task hint. The coordinator resolves the actual task, review
slot or planning round. Its policy selects a continuing, parked or fresh
thread. A user turn does not itself trigger a Team task reset.

| Policy | Developer | Reviewer |
| --- | --- | --- |
| `task_and_threshold` | Park on task change. Resume an eligible task or start fresh. | Keep a context per open review task, normally one PR. |
| `threshold` | A task change alone does not cause a reset. Turn, size and idle rules still apply. | Keep the same per-PR behavior. |
| `never` | No ordinary Team reset. | No ordinary Team reset. Planning review remains isolated. |

- **Developer.** Up to four parked contexts. A return needs the same
  adapter and an eligible thread. The default turn limit is 12 of that
  thread's own turns. A positive size limit applies at equality. Idle
  expiry needs both the configured interval (default 60 minutes) and
  at least 50,000 context tokens. Zero disables the corresponding limit.
- **Reviewer.** Up to 32 parked contexts. An open task can resume with
  the same adapter regardless of age, size or turn count. Provider and
  configured reviewer compaction are separate from this reset decision.
  A new review round on the same task is not a new task.
- **Review checkout.** The [review request](../../../apps/daemon/src/teams/TeamCoordinatorReviews.cpp)
  normally points the reviewer at the developer's task worktree. Sharing
  the checkout grants no access to the developer's thread, permission set
  or delivery records. A leader acting as reviewer stays in its own checkout.
- **Other boundaries.** Keep planning review under the active
  `planning/<round-id>` key, separate from ordinary tasks even under `never`.
  Leaders have no task reset mark. Team Refresh clears the refreshed
  members' marks. A provider handoff can retain parked entries for other
  tasks, without authorizing reuse on a different adapter.

See [ADR 0142](../../../docs/decisions/0142-team-member-resumes-task-context.md),
the [reviewer amendment](../../../docs/decisions/2026-12-09-leader-woken-at-once-reviewer-context-per-pr.md),
[policy](../../../apps/daemon/src/teams/TeamContextReset.cpp) and
[coordinator](../../../apps/daemon/src/teams/TeamCoordinatorContextReset.cpp).

## Proposed checks at the switch

1. **Resolve the destination.** Use the existing coordinator's decision.
   Bind the candidate to the member, role, task or plan round, repository,
   actual execution worktree and current revision. A matching adapter
   alone cannot prove account, model, access or source validity. Never
   select a thread by branch, PR number, task ID or prefix digest alone.
2. **Check the material that could reach the next turn.** Validate the
   destination's prior deliveries against its own worktree. Independently
   check anything carried from the outgoing history. A parked thread that
   contributes nothing to this turn must not block an unrelated safe task.
   The [runtime reset path](../../../apps/daemon/src/runtime/SessionHostContextReset.cpp)
   can write a transcript for a fresh context. Apply the transfer check
   before writing it or providing a pointer. The journal can include more
   than the immediately preceding task. A fresh thread alone proves no
   isolation if a transcript can reintroduce old data.
3. **Resume only after validation.** Restore the selected native window's
   charges, pending reservations and delivery records across restarts.
   Context markers and saved token counts are hints, never current usage
   proof. A changed worktree revision requires rechecking. It cannot
   erase charges or by itself invalidate identical authorized sources.
   Keep private receipts outside the shared Team document.
4. **Keep current work current.** Preserve the existing bounded briefing or
   resume note, task criteria, last review, findings and review delta. Bind
   the current review to its exact requested head. A new head can preserve
   the thread and approved prefix when selected source bytes and permissions
   still match. Prior findings provide history, never a verdict for the new
   head. Preserve the reviewer's permissions. Team turns receive no private
   Agent Memory in this MVP. If the named PR belongs to another checkout
   or repository, never present the current directory's prefix as facts
   about that PR. Omit optional facts when the target cannot be verified.
5. **Check again before dispatch.** Reconcile the actual native thread
   after checkout moves, journal rollback or failed provider history load.
   A failed switch cannot send task B to task A's thread with B's receipt.
   If the original checkout or review target is invalid, keep existing
   refusal rules. For unsafe prior deliveries use the
   [history refusal and clean continuation](delivery.md#history-and-invalidation).
   Do not trigger extra turns, change reset policy or advance the review.

## Scripted A → B → A checks

Use the [Team context tests](../../../tests/daemon/TeamContextResetTest.cpp)
with distinct worktrees, different markers for A and B and captured fake
provider input. Assert the selected thread, destination checkout, delivered
bytes, journal result and window charges on each leg.

| Case | Expected result |
| --- | --- |
| Developer returns within limits after restart | A resumes with its own charges. No duplicate prefix, B-only fact, tool grant or receipt. Preserve the existing task-return note. |
| Developer reaches a limit, loses an entry or changes provider | No forced resume. Apply fresh-window checks to a new context. A queued reservation stays with the original window. |
| Reviewer returns days later for the next round | When eligible, resume A despite developer thresholds. Preserve prior findings and current head. Changing unrelated code alone does not resend the prefix. |
| Developer and reviewer use the same task checkout | Independently authorize each role. Matching facts may render identically. Their threads and receipts remain separate. An unrelated local HEAD cannot stand in for a named external review target. |
| Selected source in A changes while B is active | No unsafe A resume, even with unchanged HEAD or a zero optional budget. B remains eligible if no restricted data crosses over. |
| Policy retains one thread across tasks | Keep that window's charges. Revalidate all surviving exposures for the new destination. Never assume an empty history from a task label. |
| Fresh reset, journal failure or provider fallback | Check the transcript and the thread actually used. No unsafe pointer, wrong-worktree dispatch or false receipt. |
| Task done, Team Refresh or planning review boundary | No restoration from an obsolete task or round. Keep deletion and unresolved accounting records until reconciled. |
