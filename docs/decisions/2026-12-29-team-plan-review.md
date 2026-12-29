# Optional reviewer pass on a plan before its merge

## Context

Planning is a pull request of the leader that the owner approves by merging it
([ADR](2026-12-14-team-planning-by-pull-request.md)). Reviews of the team are tied to
tasks, so a plan got no second pair of eyes.

## Decision

- The owner may have the reviewer read a plan before merging it. A review never blocks the
  merge, and nothing starts one without the owner's choice.
- The leader invites the owner with `team_planning_review_offer {number, head_commit}`.
  The daemon reads the plan's pull request and raises one `plan_review` decision only when
  it is open at that head and the team has a reviewer. Its question and its two choices,
  "Request review" (recommended) and "I'll review it myself", are the daemon's. The
  leader shows it with `request_user_decision {team_decision_id}`
  ([ADR 0112](0112-inline-user-decision-requests.md), [0114](0114-faifocode-teams.md)).
  Only the user answers, and only with one of the two choices.
- The daemon acts on the answer. No turn starts for it, except the reviewer's.
- The review is not a task. `plan_reviews` of the team keeps one record per planning round
  and head: `number`, `head_commit`, `pull_request`, `state` (`offered`, `declined`,
  `queued`, `reviewing`, `reviewed`, `no_verdict`, `failed`, `cancelled`), `decision_id`,
  `reviewer`, `verdict`, `findings` (-1 when the reply graded none readably), `text` and
  `superseded`. The newest 20 are kept.
- An idle reviewer takes a queued plan before its queued tasks and never during a running
  review. While it reads a plan it starts no task review.
- A reply without a verdict is asked for again as often as a task's. The result reaches the
  leader once. The engine opens no further round: each review is a choice of the owner.
- A new head, a closed or merged pull request, the end of planning, another round or a team
  without a reviewer withdraws the open decision and cancels the pending review. A late
  reply to a cancelled review is ignored. A reviewer that leaves hands the plan to another.
- After a restart, a delivered request that can no longer be answered is queued again; one
  still on its way is left to arrive.
- The review's read-only check covers the reviewer's own checkout, not the plan branch,
  which the leader may keep committing to.

- The request to the reviewer and the report to the leader are stored in the outbox by the
  same write that records the review, so a stop cannot keep one without the other. A
  cancelled request leaves the queues and is checked once more before it is sent. A request
  that cannot be sent ends the review as `failed` and frees the reviewer. A report that
  cannot be sent is kept and retried, and is dropped once the plan's head or pull request
  moves on.
- A leader's card for a `plan_review` decision carries `pull_request_url`, taken from the
  team's record. An agent cannot set it, the question and context stay plain text, and the
  card opens the link from its own button.

## Clients

The daemon advertises `teams.plan_review/1`. `plan_reviews` is optional in the team JSON;
the team directory omits `text`. A client that does not know the field shows the team as
before. A paired device sees the decision as any other open decision of the team, with its
question, context and two choices, and answers it through the existing decision command; it
shows no review state. A free-text answer to it is refused with `invalid_choice`.

Refresh team is refused as busy (`plan_merging`) for as long as a plan is planned by pull
request, so it never runs under a queued or running plan review.
