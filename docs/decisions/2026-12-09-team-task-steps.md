# A team task has steps; one task is one deliverable

Status: accepted. Amends [ADR 0114](0114-agent-teams.md) §6 (tasks) and the leader's
instructions.

## Problem

Leaders split a goal into many small tasks: the change, then a follow-up for a review
finding, then a task that only runs the tests. Each task gets its own worktree, branch, pull
request and review passes, so one deliverable costs several assignments, several reviews and
many more provider requests than the work needs. The follow-ups and the checks also wait on
each other through `depends_on`, so the team spends its turns handing work along instead of
doing it.

## Decisions

1. **A task can have ordered steps.** A step has a title and a kind: plain, `follow_up` or
   `verify`. A task still has one owner, one worktree, one branch, one pull request and one
   review, whatever its steps. The task id stays `T-n`: branches, agent messages and paired
   devices already name tasks by it.
2. **Every criterion belongs to one step.** The criteria list stays flat and in order; a
   criterion carries the index of its step (`"step"` in the team document, absent for a task
   without steps), and the criteria of a step are contiguous. Marking criteria met, the
   review brief, the completion check and finding hand-overs keep working on the flat list.
   The limit stays 20 criteria per task, steps included, the bound paired devices read.
3. **A step's state is derived, never stored.** A step is done when it has criteria and all
   of them are met, or when its task is Ready or Done. The current step is the first one not
   done, while the task is In progress or Blocked.
4. **New leader tools.**
   - `team_task_create` takes `steps: [{title, kind, criteria}]` instead of `criteria`.
   - `team_task_step_add` appends a step, with its criteria, to a task that is not done.
     A task without steps first gets one step, titled after the task, that holds its
     existing criteria.
   - `team_task_step_remove` (and the desktop's `team.task.step.remove`) removes one step,
     with its criteria and their marks, from a task that is not done and keeps another step;
     the steps after it move up. A task keeps at least one step: its last step's criteria
     change through `team_task_criteria`. The history records the step's title, kind and
     criteria. Only the leader of a team whose leader writes the requirements, or the user,
     removes a step. A removed step that was a folded task does not bring that task back.
   - `team_task_fold` moves a To do task that never started (no owner, worktree, branch,
     commit or pull request, and no open decision about it) into another open task as its
     last step, with its criteria and their marks. Tasks that waited for the folded task wait
     for the target instead. The folded task is removed from the board, and the target's
     history records it.
   - `team_task_criteria` (and the desktop's `team.task.criteria.set`) keeps a step's
     criteria in their step; a new criterion joins the step of the one before it.
   A step created or added needs at least one criterion, so a team whose requirements are
   written elsewhere (`leaderWritesRequirements` off) gets steps from the user, not from its
   leader. A folded task without criteria becomes a step without criteria, done only when
   its task is Ready.
5. **The leader plans deliverables.** Its instructions say: one task per deliverable; a
   follow-up or a fix is a step of the task it follows; checking (build, tests, screenshots)
   is the task's last `verify` step; a separate task only for another repository, a change
   that merges on its own, or work that truly runs in parallel. The developer's assignment
   lists the criteria grouped by step and names the current step.
6. **The desktop shows the steps.** The task dialog lists them with their criteria, the step
   in progress open and the others collapsed, and, while the task is not done and has more
   than one step, a remove button on each that asks before it sends `team.task.step.remove`; the board shows the current step under the
   title. As in `mockups/qt/evidence/team-epics/`, a team with any stepped task heads its
   board Epics and counts steps done instead of criteria met, and the task dialog is 768
   pixels wide with three facts to a line. The mock's state and lane badges in the dialog
   header wait for a header slot in the Két kit's dialog; until then they stay at the top of
   the body. The mock's reason for an epic kept apart has no field in the team document and
   is not shown.

## Existing teams (backfill)

Nothing is migrated. A task without steps is read, shown and run as before, and a team
document from an older build loads unchanged. Teams already running finish what they
started:

- Tasks In progress, In review, Ready or Blocked keep their worktree, branch and pull
  request; they are never folded.
- The leader of such a team can fold its To do tasks into the task they follow with
  `team_task_fold`, and add follow-ups as steps from then on. Its next turn has the new
  instructions; nothing starts a turn for this change.
- An older daemon that reads a document with steps ignores them and sees the flat criteria,
  so a downgrade keeps every task workable.

## Consequences

- One deliverable is one assignment and one review instead of several.
- The remote view sends `steps` and each criterion's `step` as additive fields; a phone that
  does not read them still shows the flat criteria.

## Not decided here

- A review checkpoint at the end of a step, before the whole task is reviewed.
- Recording the commit that finished a step.
- Requiring the leader to give a reason for a task that could have been a step.
