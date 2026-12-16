# A team has up to ten developers and three reviewers

Status: accepted. Amends [ADR 0114](0114-agent-teams.md) §1 (team size) and §2 (sharing
review requests), [the 2026-12-14 decision](2026-12-14-leader-reviews-without-reviewer.md)
(zero, one or two reviewers) and [ADR 0116](0116-teams-on-paired-devices.md) (members on a
paired device).

## Problem

A team had one leader, one to five developers and up to two reviewers. A goal with more
independent lanes than five needed a second team, and a team with five busy developers
kept two reviewers' queues long.

## Decision

1. **Ten developers.** A team has one to ten developers. New team offers 1 to 10; Add
   member adds up to the room left at once. An eleventh is refused with `team_full`
   ("The team has ten developers.").
2. **Three reviewers.** A team has zero to three reviewers. New team offers 0 to 3, and a
   plan names two or three in `reviewers`. In the team's settings a reviewer is added
   while the team has fewer than three; a fourth is refused with `role_taken` ("The team
   has three reviewers, the most a team has."). An unnamed reviewer takes the next free
   name: "Reviewer 2", then "Reviewer 3".
3. **Sharing requests among three.** The rules of ADR 0114 §2 hold for any number of
   reviewers: the reviewer of the task's last round, otherwise an idle one, otherwise the
   one with the shortest queue (the first to join on a tie). When a reviewer's slot empties,
   it takes the oldest eligible queued task from the busiest other reviewer that has one;
   a reviewer keeps its review in flight, and its next task while it has none in flight.
   A reviewer that leaves hands its queue to the others by the same rules.
4. **Addressing.** With several reviewers, `reviewer` names the one that reviews the
   sender's tasks. When that is not one reviewer, `ambiguous_role` says how many there
   are and names every number.
5. **Paired devices.** A team's summary and `team.get` list every member, at most 14:
   the leader, ten developers and three reviewers. `remote::maximumMembers` follows the
   daemon's limits. The host accepts up to ten developers in one `team.member.add` from a
   paired device. A paired client and the hosted contract that still cap a request at
   fewer members keep working; they offer less than the host accepts until they are
   updated.

## Consequences

- A full team runs up to fourteen conversations. The turn budget, the stall checks and
  the digest are per team and unchanged; a larger team spends its budget sooner.
- The team document format is unchanged: `reviews` already held one slot per reviewer.
- Nothing migrates: a team stored before this decision is within the new limits.
