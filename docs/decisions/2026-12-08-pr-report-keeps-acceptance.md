# Reporting the pull request keeps a task's acceptance; an unverified merge asks the user

Status: accepted. Amends [ADR 0134](0134-exact-head-task-completion.md).

## Problem

ADR 0134 binds a Ready task's acceptance to a digest of the task. The task's pull request link
was part of that digest. Developers open the pull request after the review accepted their head
and record its link on the task, as the assignment asks. That report changed the digest, so the
daemon withdrew the acceptance and blocked the task ("Acceptance changed"). The leader then
merged the pull request, and the daemon refused to take the merge as the task's completion,
because the acceptance was gone.

Only the user's completion override could close such a task. The daemon only wrote a note in the
task's history, and no one was asked. Members waited for the task with `team_wait`, which
counts as work, so the stall watchdog never fired either. The team stood still until the user
looked.

## Decisions

1. **The pull request link is not part of the acceptance.** Recording it, or changing it, is a
   report on the accepted head, not a change of the work. Completion still checks the merged
   pull request's head, branch, repository and integration target against the acceptance
   (ADR 0134), so a link to other work still fails closed.
2. **An unverified merge asks the user.** When a task's pull request is merged but the merge
   cannot be taken as its completion, the daemon raises a `merged_unverified` decision on the
   task, once per task. The choices are:
   - *Close the task*: records the user's completion override (`user_completion_override`,
     no verified merge, no reviewer verdict), as `team.task.move` with `user_override` does;
   - *Keep it open*: leaves the task to the leader, through another review.

## Consequences

- The case that stalled teams most often, a pull request reported after review, now finishes
  on merge with no one's help.
- Any other unverified merge reaches the user as a decision on the team page, and so stops the
  team as the user's question does, instead of standing still unseen.
