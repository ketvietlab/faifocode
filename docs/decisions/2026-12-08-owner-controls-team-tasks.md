# The user controls a team's tasks from the desktop

Status: accepted. Builds on [the leader closes p2 findings](2026-12-08-leader-closes-p2-findings.md)
and amends [ADR 0132](0132-bounded-review-arbitration.md) (who may close a finding) and
[ADR 0114](0114-agent-teams.md) §3 (the user's task requests).

## Problem

The user owns the team, but the desktop let them do little with its tasks. The task dialog
showed the criteria with "Only the leader changes these" and offered only Hand over. The
daemon already accepted most changes from the `user` actor on `teams.tasks/1` (edit a task,
set its criteria, mark them met, block it, send it back to To do, close it with a note), yet
no control sent them. And no one, the user included, could close a `p0` or `p1` finding
without another review pass: a finding the user judged wrong kept the task blocked.

## Decisions

1. **The task dialog has the user's controls.** Its footer adds:
   - *Edit…*: title, description (Markdown), the tasks it waits for, and the acceptance
     criteria, which the user rewrites, adds, removes and marks met. The desktop sends
     `team.task.criteria.set` when the texts changed, then `team.task.update` with the title,
     description, `depends_on` and the marks by their place in the new list.
   - *Change state…*: close the task (`team.task.move` to `done` with `user_override` and a
     required note, as before), send it back to To do (its owner lets go of it), or block it
     with a required question. Only the changes the daemon allows from the task's state show.
   - *Close findings…*, while the task is in progress or blocked and its review record has
     open findings (below).
   The note under the criteria no longer says only the leader changes them.
2. **The team page has *New task…*** beside the task filter: title, description, criteria and
   dependencies, sent as `team.task.create`.
3. **The user closes findings of any severity.** `team.task.findings.close` (`{team_id,
   task_id, findings: [{id, status, task?, criterion?}], note}`) closes open findings as
   `accepted`, or `handed_over` to another open task, which gets the criterion, as the
   leader's `accept_findings` does, but:
   - any severity, `p0`, `p1` and `unknown` included, and a mandatory rule;
   - at any review pass, without the leader's fences on decisions or the integration branch;
   - with a required note, which the task's history keeps as the reason. The findings record
     the reason code `owner_closed` and the actor `user`.
   Every finding that blocks the task is closed at once, the task's criteria must be met, its
   dependencies done, its owner a developer, and its checkout readable and clean; the
   acceptance names that head. The task becomes Ready with the acceptance source
   `owner_acceptance`, whose actor must be `user`, and the merge follows as for any accepted
   task. Only `user` can be that actor: agents act under their session ids, and the agent
   tools never take an actor.
4. **A stored record keeps the rule.** A `handed_over` or `accepted` finding above `p2`, or
   with an unknown impact or scope or a mandatory rule, is valid only with the actor `user`;
   such a finding no longer blocks. The same finding in a leader's name is rejected when read.
5. **Legacy records stay with Close task.** A task whose review left no structured findings is
   closed with *Change state… → Close the task*, which records `user_completion_override`.
