# The leader closes p2 findings once the reviewer had its passes

Status: accepted. Amends [ADR 0132](0132-bounded-review-arbitration.md) (leader decision
contract and finding statuses) and [the 2026-11-30 decision](2026-11-30-owner-review-pass-limit.md)
(what the leader does at the limit).

## Problem

At the review limit, a task whose findings were not *minor* had no way forward the leader
could take. A `p2` finding that names a requirement or a required check cannot be accepted at
the limit, cannot be deferred (that needs an outside-task preference), and can be resolved
only as `fixed` with a host receipt for two narrow prose recipes. Nor could the leader record
that the work moved to another task.

The local journals of the installed daemon show the result. Between 2026-12-01 and
2026-12-08, leaders of 20 teams were refused `request_review` about 45 times with
`user_decision_required`, and the user answered all 40 `review_pass` decisions of that week
with "Allow one more review pass". Leaders were also refused when closing findings
(`finding_fix_unsupported`), closing tasks without an acceptance, and editing a task's
description or dependencies.

One team on 2026-12-08 shows the loop. Its first task had two `p2` requirement findings after
two passes. The user chose "accept with handover" and then "close without another review".
Neither could be carried out, so the leader asked for review three more times on the same
unchanged commit. It also called the tool named `team_review_accept` believing it accepted
the task, while it grants one more pass. Four passes and seven decisions later the task was
still blocked, and the three tasks depending on it waited.

## Decisions

1. **`accept_findings`.** The leader's version 1 decision gets a third action. The other
   two are `request_review` and `resolve_findings`.

   ```json
   {
     "version": 1,
     "action": "accept_findings",
     "expected_team_revision": 21,
     "expected_task_revision": 20,
     "head_commit": "cccccccccccccccccccccccccccccccccccccccc",
     "resolutions": [
       {"id": "f1", "status": "handed_over", "reason": "route_verifies",
        "task": "T-2", "criterion": "The route verifies the token before any read."},
       {"id": "f2", "status": "accepted", "reason": "owner_scope"}
     ]
   }
   ```

   It takes no `evidence_id` and no `confidence`. Unknown fields, a `handed_over` row
   without `task` or `criterion`, and an `accepted` row with either are refused.

2. **What the leader may close.** The leader may close a finding with severity `p2` or
   `nit`, no mandatory rule, and a known impact and scope. Any impact counts, including
   `requirement` and `required_check`. Every blocking finding must be closed in the same
   decision, or nothing is closed. `p0`, `p1`, `unknown` and mandatory findings still need
   the reviewer.

3. **When.** The task must have had the team's automatic passes (`max_rounds`; `min(2, max_rounds)` before [the 2026-12-08 decision on automatic passes](2026-12-08-max-review-passes-run-automatically.md)), so
   the reviewer always reads the work at least that often. Every other fence of
   `resolve_findings` applies:
   - the actor is the team's leader and is not the task owner;
   - the revisions are exact;
   - the checkout is clean and at `head_commit`;
   - every criterion is met;
   - the dependencies are done;
   - no decision is open on the task;
   - no review is running.

   `review_tampered` and `review_interrupted` still require a retry.

4. **Handed over.** The target must be another task of the team that is not done. It gets
   the criterion, unmet, with an entry in its history that names the finding and the task.
   The finding is stored as `handed_over` with `owner` set to the target task id. A team
   whose requirements are written elsewhere cannot hand over; the leader accepts the finding
   instead, or asks the user.

5. **The record.** Each finding keeps its reviewer facts. It gains the leader as `actor`,
   the reason, the head as `resolved_revision` and the time, with no receipt. The statuses
   are valid only on a finding the leader may close, so a stored record that carries them
   elsewhere fails closed.

   The task becomes Ready with the acceptance source `leader_acceptance`. Its history gets
   `findings_accepted` and never `review_accepted`: no reviewer verdict is manufactured.
   Merge and close follow as for any Ready task.

6. **The tool is `team_review_decide`.** It replaces `team_review_accept`. The leader's
   instructions say to use `accept_findings` once only p2/nit findings remain, instead of
   asking the user or requesting a review of an unchanged commit.

7. **The leader edits any task.** Through `team_task_update` the leader changes any task's
   title, description and `depends_on`, adds a note and sets the pull request, as the
   coordinator already allowed. Moving a task and marking its criteria stay its owner's.

8. **The limit message names the task.** "This task's review pass limit is now N" replaces
   "The team's Max review passes is now N". The number is the task's limit, and the team
   setting is unchanged.

## What this does not change

- Max review passes stays the user's limit on review passes (2026-11-30). This decision gives
  the leader a way to close a task, not more passes.
- `resolve_findings`, `accepted_at_limit` and the merge gates work as before.

## Tests

`TeamReviewPolicyTest` covers which findings the leader may close, the all-or-nothing rule,
the stored statuses failing closed, and the strict request. `TeamFindingResolutionTest`
covers handover and acceptance after the automatic passes: the target's criterion, Ready with
`leader_acceptance`, the history, and no replay. It also covers the refusals: before the
passes, for `p1`, a partial close, a missing or self target, and a developer actor.
`TeamAgentToolsTest` and `TeamBranchNameTest` cover the leader's task edits and the refusal
to move a task or mark its criteria.
