# Max review passes is the owner's limit

Status: accepted; decision 1 is amended by [the 2026-12-08 decision on automatic passes](2026-12-08-max-review-passes-run-automatically.md),
which runs every pass up to the setting automatically; amended by [the 2026-12-08 decision](2026-12-08-leader-closes-p2-findings.md),
which lets the leader close p2 findings and renames `team_review_accept` to
`team_review_decide`; amended 2026-12-23: with `developer_fixes_minor` on, p2 and nit
findings of a requirement or required check at the last pass go back to the developer, whose
fix needs no pass, instead of blocking the task (ADR 0114). Amends [ADR 0114](0114-agent-teams.md) (*Review rounds*, §2 and §7) and
[ADR 0132](0132-bounded-review-arbitration.md) (leader arbitration and blocking findings).

## Problem

A team's Max review passes (1 to 5) did not limit how often a task went around. The
automatic limit worked: past it the task was blocked for the leader. But the leader's
`request_review` granted one further pass each time it was called, with no bound, and a
blocked task has no other way forward that a leader can usually take: `resolve_findings`
needs a host receipt that exists for two narrow recipes only.

The local journals of the installed daemon show the result. Of 198 reviewed tasks in teams
set to one pass, 102 had more passes than the setting (52%); of 165 in teams set to two,
30 had more (18%). The leader granted a further pass 159 times and closed findings with
evidence zero times. The structured findings behind those rounds were mostly `p2` and
`nit`; three of 56 records held a `p1`.

An owner who sets one pass wants the task to move. The setting has to mean that.

## Decisions

1. **The setting bounds what the leader can grant.** The automatic limit stays as ADR 0132
   has it: `min(2, max_rounds)` passes run by themselves, a further one needs the leader's
   `request_review`. The leader grants it only while the task has had fewer passes than
   `max_rounds`. A round that was not counted (`no_verdict`) is asked again as before.

2. **A pass beyond the setting is the user's to allow.** `request_review` on a task
   blocked at `round_limit` with `round >= max_rounds` starts no pass. The daemon raises
   one decision of kind `review_pass` on the task ("T-n had its N review passes and still
   has findings. Allow one more pass?", choices "Allow one more review pass" and "No more
   passes") and refuses the command with `user_decision_required`, naming the decision.
   Asking again while it is open raises nothing new. The first choice binds one pass to the
   task's current commit and sends it to review; the developer is not woken for it. Any
   other answer, written ones included, leaves the task blocked for the leader to close or
   hand over, and says so in the task's question. Each further pass is asked for again.

3. **The last allowed pass keeps minor findings on the task.** When a pass with
   `round >= max_rounds` ends with findings and every blocking one is *minor*, the task
   becomes Ready instead of blocked. Minor is: severity `p2` or `nit`, impact `behavior`
   or `preference`, `mandatory_rule` false. Those findings are stored with the status
   `accepted_at_limit`; the verdict in the history has the outcome `accepted_at_limit`, and
   the leader's line reads "… findings (…). None of them blocks: ready to merge." A `p0`,
   `p1` or `unknown` severity, a `requirement` or `required_check` or `unknown` impact, a
   mandatory rule, a legacy (unstructured) reply or a contradictory record still blocks, at
   every pass. The status is valid on a minor finding only, so a stored record that carries
   it elsewhere fails closed. Before the last pass nothing changes: the same finding goes
   back to its developer.

4. **The reviewer is told which pass is the last.** The review request of a pass with
   `round >= max_rounds` says so and states what blocks at it, so the grading is made with
   its consequence known. The leader's instructions and the `team_review_accept` tool
   description say that the setting is the user's limit.

5. **A pass keeps the limit it started with.** The task records the team's `max_rounds`
   when a pass starts (`pass_limit`), beside the automatic `round_limit`. The review
   request and the verdict of that pass both read it, so a setting changed while the
   reviewer reads neither turns its findings into kept ones nor takes back what it was
   told. A changed setting applies from the next review request, as ADR 0114 has it. A task
   without the field (a pass an earlier build started) reads the team's current setting.

## What this does not change

- No reviewer verdict is manufactured, and the leader still cannot close or defer a `p0`,
  `p1` or mandatory finding. ADR 0132's evidence-gated `resolve_findings` is as it was.
- A finding accepted at the limit is not marked fixed. It stays in `review_findings` with
  its evidence reference, visible on the task.
- Merges gate on the same `review_policy::blocks`, which is why Ready follows from it.

## Consequences

- With one pass, a task whose review finds only minor issues is Ready after that review. A
  task with a blocking finding waits for the user once the developer has fixed it, instead
  of circling between the leader, the developer and the reviewer.
- A user who wants more automatic leeway raises Max review passes; the leader then grants
  passes up to that number without asking.
- The user's decision belongs to the block it was asked at. When the task leaves that
  `round_limit` block (its developer moved it meanwhile), the open `review_pass` decision
  is withdrawn, so its answer cannot grant a pass for work blocked later; the leader asks
  again when the task is blocked again.
- New English strings have no Vietnamese catalog entry, as the 2026-11-18 decision allows.

## Tests

`TeamFindingResolutionTest` covers the grant below the setting, the decision past it (asked
once, allowed, declined, a written answer), the last pass by severity and impact, a
one-pass team and the unchanged earlier pass. `TeamReviewPolicyTest` covers which findings
are accepted at the limit and that the status fails closed on any other finding.
