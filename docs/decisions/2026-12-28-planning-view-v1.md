# Planning view v1

Status: accepted, 2026-12-28. Extends [ADR 0116](0116-teams-on-paired-devices.md)
and the [Planning engine](../team-planning-engine.md).

## Ownership

The Pro daemon projects Planning from the Team journal and trusted Git host
observations. Desktop and paired devices render the same projection. Approval
is the verified merge of the Planning pull request. Clients can open its URL.
The owner opens or ends Planning through the existing owner workflow.

Planning round numbers are scoped to a team and refer to PR Planning. Team
Refresh owns a separate namespace. A legacy Planning flag or worktree-round ID
does not establish a PR Planning round. History begins with recorded rounds.
Keep `team.planning.sdd.get` and existing local Team fields compatible.

## Wire contract

The [JSON examples](../../tests/daemon/fixtures/team-planning-view-v1.json)
contain complete requests and results. Optional keys are omitted unless
specified. Round and revision selectors are positive integers. The displayed
SDD revision may be zero before declaration or a check. This is independent
of the enclosing Team revision.

| Read | Request fields | Successful result |
| --- | --- | --- |
| `team.planning.overview` | `team_id` | `ok`, `planning` (latest round view or null) |
| `team.planning.history` | `team_id`, `before?`, `limit?` | `ok`, `rounds`, `has_more`, `next_before?` |
| `team.planning.round.get` | `team_id`, `round`, `revision?` | `ok`, `planning` |

History is newest first. `before` excludes that round and every newer round.
`limit` defaults to 20 and accepts 1–50. When more records exist,
`next_before` is the last returned round number. Each entry includes
`round`, `workflow`, `stage`, `tasks_total`, `revisions`, and any available
`format`, `feature`, and `pull_request`. Revision summaries contain
`revision`, `document_state` (a document status from the table below), and
`issues` (the number of diagnostic locations). List retained checks newest
first, including the latest if it exists. A revision selector that identifies
the current check returns the full view. An older check returns round identity,
`revision`, `documents`, and `document_issues` only. It cannot inherit current
approval, task counts, outcomes or next action.

A full view includes `round`, `workflow` (`standard` or `spec_driven`),
`stage`, `steps`, `next`, and `tasks`. Spec-driven rounds include `format`
(1 or 2) and `revision`, with `feature` once declared. The optional
`pull_request` carries `url` and `number`. The steps appear in order
Documents, Approval, Tasks and Delivery. Standard starts at Approval.
Each step has `id`, `state` and optional integer `done`, `total` and
`issues` counts. Before the plan is approved, the task counts are zero.
The task counts partition `total` into `done`, `ready`, `in_review`,
`in_progress`, `todo`, and `blocked`. Tasks use verified round links.
`done` is a board count. Delivery requires affirmative evidence for the
linked deliverables and a completed handoff when required.

Document rows have `id`, `state`, and optional repository-relative `path`.
`document_issues` groups identical English diagnostic sentences across
documents. Each group has `message` and `places`. A place has `id` (a
source item ID or the empty string), `line` (one-based or zero at file
level), and an optional repository-relative `path`. Exact duplicate places
appear once. Spec Kit document IDs are `constitution`, `specify`, `plan`,
`checklist`, `tasks`, `analyze`, and `agents`. Earlier format document IDs
are `proposal`, `specs`, `design`, and `tasks`. An absent optional
`AGENTS.md` is `not_used` after the check, and is excluded from document
progress counts. V2 reports `gaps` as items with `id`, `reason` and optional
`task_id` and `archived: true` on verified archived task links.

The daemon detects a moved PR head through the trusted host identity, including
while the PR is open. A stale check holds approval. A verified approval with work
remaining shows progress or evidenced gaps. Ended, delivered and archived rounds
have `next.who: "none"` and terminal presentation. A cancelled round never
inherits approval. A V1 archive requires its verified receipt. Refresh preserves
Planning history and its verifiable task links.

## English presentation

| Stage | Label | Next code | Who | Next sentence |
| --- | --- | --- | --- | --- |
| `writing` | Writing | `write_plan` | `leader` | The leader is writing the plan. |
| `needs_changes` | Needs changes | `fix_documents` | `leader` | The leader fixes the document issues and checks again. |
| `waiting_owner` | Waiting for you | `review_plan` | `owner` | Review the plan and merge its pull request. |
| `needs_check` | Needs another check | `check_pr_head` | `leader` | The plan changed after it was checked. The leader checks the new commit. |
| `in_progress` | In progress | `create_tasks` | `leader` | The leader creates the tasks from the approved plan. |
| `in_progress` | In progress | `complete_tasks` | `team` | The team is working on this plan. |
| `gaps` | Delivery gaps | `close_gaps` | `team` | The team supplies the missing delivery evidence. |
| `delivered` | Delivered | `none` | `none` | The plan was delivered. |
| `ended` | Ended without approval | `none` | `none` | Planning ended without approval. |
| `archived` | Archived | `none` | `none` | The plan was archived. |

| Code family | English labels |
| --- | --- |
| Step ID | `documents` Documents, `approval` Approval, `tasks` Tasks, `delivery` Delivery |
| Step state | `done` Complete, `now` In progress, `problem` Needs attention, `waiting` On hold |
| Document state | `ready` Ready, `issues` Needs changes, `waiting` Waiting for another document, `not_checked` Not checked, `not_used` Not used, `missing` Missing, `unreadable` Unreadable |

Clients highlight the next line for `who: "owner"`. Closed rounds display the
stage label and omit the action and progress indicators in the compact view.

| Error | English sentence |
| --- | --- |
| `invalid_payload` | The Planning request is invalid. |
| `team_not_found` | This team is unavailable. |
| `planning_round_not_found` | This Planning round is unavailable. |
| `planning_revision_not_found` | This Planning revision is unavailable. |
| `response_too_large` | There are too many Planning details to show. |

Validation and delivery explanations use controlled English sentences with
source locations in separate fields. Raw host errors and internal failure
codes are excluded from the view.

## Compatibility, authorization and bounds

`team.list` and `team.get` add `planning: {round, stage}` for a team with
a Planning view and `planning: null` on a supporting engine for a team without
a round. Absence selects the older client behavior. Task rows add an optional
`planning_round` integer for verified associations. The Team revision advances
on view changes, including document checks, trusted PR changes and delivery
evidence. Existing revision fences retain their target-part semantics.

Paired reads require `teams.read`. The paired owner can pass existing
`planning`, `planning_mode`, `planning_workflow` and `planning_sdd_version`
on `team.create` and `team.update` under ADR 0116's `teams.write`, catalog
and settings revision fences, and once-only command replay. The daemon checks
the same valid combinations and preconditions as local PR Planning.
Approval and merge authority stay with the existing verified Git workflow.

All detailed fields travel in the sealed result and use ADR 0116's limits.
Use allowlisted fields, known diagnostic and gap text, safe relative document
paths and verified PR URLs. Keep raw validation, manifests, file contents,
local paths and other journal internals out of the projection. If a history
page must be shortened to fit, preserve order and the exclusive cursor. A
single value that cannot fit returns the size error. An older relay can refuse
an unrecognized read. Clients keep their existing Planning behavior in that case.
