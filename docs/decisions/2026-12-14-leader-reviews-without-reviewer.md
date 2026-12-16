# A team may have no reviewer; its leader reviews

Status: accepted. Amends [ADR 0114](0114-agent-teams.md) §1 (one or two reviewers) and §2
(review rounds). [2026-12-16](2026-12-16-larger-teams.md) allows up to three reviewers.

## Problem

A team had to keep at least one reviewer. A user who wants fewer agents had no way to
let the leader review, and could not remove the last reviewer without deleting the
team. An independent reviewer is a choice the user makes, not a rule the team enforces.

## Decision

1. **Zero, one or two reviewers.** New team offers 0, 1 or 2 reviewers. A plan sends an
   empty `reviewers` array for none. In the team's settings the last reviewer can be
   removed, and a reviewer can be added again at any time. A third is still refused
   with `role_taken`; `last_reviewer` is no longer returned.
2. **The leader reviews while there is no reviewer.** The daemon gives the leader the
   team's one review slot. Each task in review is sent to the leader as the same review
   request a reviewer gets, with the same diff, criteria, verdict line and round limits.
   Its reply is recorded as the round's verdict, so findings go back to the owner and a
   clean verdict moves the task to Ready. The acceptance this seals has the source
   `leader_review`, checked by the leader's role. The leader is still not the task's
   owner.
3. **No context switch.** The leader reviews in its own conversation. It is not moved
   into the task's worktree; the request names the worktree, and the leader reads and
   tests it by its path. It keeps its context: the per-task context reset of a
   reviewer does not apply. The review turn uses the team review profile, like a
   reviewer's turn: it may read, build and test, and cannot change the work. Team tools
   stay available in that turn.
4. **A reviewer takes over, and hands back.** A reviewer that joins takes the leader's
   slot. The review in flight is asked again as the same round, then the queue follows.
   The leader's late answer is ignored. When the last reviewer leaves or its
   conversation is deleted, its reviews go back to the leader the same way, and the team
   is not paused.
5. **The leader must be able to review.** A leader reviews only on an agent that can:
   Claude, or Codex under the team's Full access. Otherwise creating a team without a
   reviewer, removing the last reviewer, or moving such a leader to another agent is
   refused with `reviewer_unsupported`. A deleted last reviewer under such a leader
   pauses the team for a reviewer, as before.

## Consequences

- A team with many developers and no reviewer reviews one task at a time, in the
  leader's turns. The Team page offers no queue banner for it: the user chose it.
- The `reviewer` address in agent messages names the leader while it reviews.
- Older daemons refuse an empty `reviewers` array with `invalid_payload`.
