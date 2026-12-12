# A team can plan with the user before the leader creates tasks

Superseded for current teams by the [shared Markdown plan](2026-12-12-team-plan-document.md). The round contract remains for older clients.

Status: accepted. Amends [ADR 0114](0114-agent-teams.md) (how the leader starts).

This describes the legacy Planning flag. The repository-backed round contract is
defined in [Team Planning engine](../team-planning-engine.md).

For a repository-backed round, the daemon uses the normal PR merge with the accepted
head as a precondition and checks the pinned destination before and after. A changed
destination keeps Planning open for the owner. These checks are not an atomic
destination fence.

The owner finalization workflow in [Team Planning engine](../team-planning-engine.md)
supersedes this decision's independent Planning reviewer requirement. The existing
review policy continues to apply to implementation tasks.

## Problem

A new team's leader is told to plan the work and create tasks at once. A user who wants to
discuss the goal first, ask the leader questions and agree on the approach before anything
is built had no way to keep the leader from creating and assigning tasks in its first turn.
The first plan decision only holds assignments; the tasks exist already.

## Decision

1. **A planning option.** `team.create` takes `planning` (default false). The New team
   dialog offers it as "Plan with the leader first: no tasks until I end planning". The
   team stores it as `planning`.
2. **The leader plans in its conversation.** While `planning` is set:
   - the leader's first turn asks it to discuss the goal and propose the tasks and steps,
     and to create none;
   - its conversation context says that `team_task_create` is refused until the user ends
     planning;
   - `team_task_create` by the leader fails with `team_planning`. The user can still create
     tasks.
3. **The user ends it.** `team.update {planning: false}` ends planning, from the team
   page's "Planning with the leader" banner. Only the user can change `planning`; a member
   gets `forbidden`. When planning ends, the team records "Planning ended." and wakes the
   leader to create the tasks they agreed on and assign them.

## Consequences

- The first plan decision still applies afterwards, to the assignments of the tasks the
  leader then creates.
- Paired phones do not send or show `planning` yet: a team created there never plans first,
  and a planning team created on the Mac is ended from the Mac. Adding it to the remote
  team view and `team.create` is a change to the paired-device contract
  ([ADR 0116](0116-teams-on-paired-devices.md)).
