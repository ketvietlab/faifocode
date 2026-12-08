# The leader is woken at once; a reviewer keeps one context per pull request

Status: accepted. Amends [ADR 0114](0114-agent-teams.md) §7 (the digest's quiet period),
[the batched delivery decision](2026-11-25-team-batched-delivery-and-leader-interrupt.md)
§2 (bursts to members) and [ADR 0142](0142-team-member-resumes-task-context.md)
(reviewer contexts).

## Problem

1. An actionable update reached an idle leader only after 20 s with no further update. A
   burst restarted the timer each time, so a developer's question or a finished review often
   waited half a minute or more before the leader saw it, while the team stood still.
2. A reviewer that turned from one pull request to another lost the first one's context
   whenever any reset rule held for it: twelve turns, the size threshold, an hour at rest
   with a large context, or a fifth review in between. Its next round of that pull request
   then started from a briefing and read the branch again.

## Decisions

1. **No quiet period.** The default quiet period is 0: the digest is sent to an idle leader
   as soon as the change that wrote an actionable update is stored. A busy leader still reads
   it when its turn ends, and a turn that is about to start still takes the due digest with
   it. Updates written by one change still make one digest. Messages already waiting together
   for an idle member are still delivered as one turn, without waiting for more.
2. **One reviewer context per pull request.** A reviewer's context belongs to the task it
   reviews, which is one branch and one pull request:
   - it starts fresh only when the reviewer turns to another task, and the context it leaves
     is parked under that task;
   - the turn threshold, the size threshold and the cold-cache rule do not apply to it; the
     provider's own compaction bounds it, as for the leader;
   - a return to the task resumes its parked context whatever its age, size or turn count,
     unless the member now runs another provider;
   - the reviewer keeps the contexts of all the team's open tasks (at most 32, to bound the
     team document), and lets one go when its task is done;
   - this holds under the `task_and_threshold` and `threshold` policies; `never` still keeps
     one context for everything.
   Developers keep the rules of ADR 0114 §11 and ADR 0142.

## Consequences

- The leader starts more turns: one per change that needs it while it is idle, instead of
  one per quiet period. The team's budget of automatic turns still bounds them.
- A long-lived pull request's reviewer context can grow large and be expensive to rewrite
  into a cold cache. That cost replaces a fresh briefing and a full reread of the branch.
