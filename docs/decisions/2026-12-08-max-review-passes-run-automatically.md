# Max review passes is the number of passes that run by themselves

Status: accepted. Amends [ADR 0132](0132-bounded-review-arbitration.md) (*Bounded rounds and
arbitration*), [the 2026-11-30 decision](2026-11-30-owner-review-pass-limit.md) (decision 1)
and [the 2026-12-08 decision](2026-12-08-leader-closes-p2-findings.md) (when the leader closes
findings).

## Problem

A team's Max review passes (1 to 5) did not set how many passes run on their own. The daemon
ran at most `min(2, max_rounds)` passes; each pass from the third up to the setting needed the
leader's `request_review`. The task blocked at every such pass, the leader was woken for it,
and the history said "T-n had 2 review passes; the team now allows 2" on a team set to five.
A user who raised the setting to give the team more room saw it have no effect.

## Decisions

1. **Max review passes runs automatically.** Up to `max_rounds` passes, findings go back to
   the developer and the next hand-in goes to review, with no leader step. The pass at the
   setting is the last: at it, minor findings are kept (`accepted_at_limit`) and blocking ones
   block the task for the leader, as before.
2. **Past the setting, the user decides**, unchanged: the leader's `request_review` raises
   the `review_pass` decision.
3. **The leader closes `p2` and `nit` findings after those passes**, `round >= max_rounds`.
4. A pass keeps the limit it started with (`round_limit`, `pass_limit`); a changed setting
   applies from the next review request. The leader's grant below the setting remains, for a
   task blocked at a lower limit before the setting was raised.

## Consequences

- With the default of two passes nothing changes.
- A team set higher spends fewer leader turns, and a task blocks only once, at its last pass.

## Unlimited (2026-12-28)

Max review passes may also be Unlimited (`max_rounds: 0`,
[ADR 0114](0114-agent-teams.md)). Decision 1 then has no pass "at the setting": every pass
with blocking findings goes back to the developer, and decisions 2 and the last-pass rule do
not arise. The leader closes `p2` and `nit` findings after two passes, the default, and the
team's automatic turn budget is what stops it.
