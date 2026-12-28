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
SDD revision may be zero before the first V2 check. An earlier-format round
only carries a revision when recorded. These revisions are independent of the
enclosing Team revision.

| Read | Request fields | Successful result |
| --- | --- | --- |
| `team.planning.overview` | `team_id` | `ok`, `planning` (latest round view or null) |
| `team.planning.history` | `team_id`, `before?`, `limit?` | `ok`, `rounds`, `has_more`, `next_before?` |
| `team.planning.round.get` | `team_id`, `round`, `revision?` | `ok`, `planning` |

While team deletion is in progress, overview and history return `team_deleting`.
Round lookup remains available to authorized local and paired clients under the
same `.get` rule as other Team reads.

History is newest first. `before` excludes that round and every newer round.
`limit` defaults to 20 and accepts 1–50. When more records exist,
`next_before` is the last returned round number. Each entry includes
`round`, `workflow`, `stage`, `revisions`, and any available
`tasks_total`, `format`, `feature`, and `pull_request`. Revision summaries contain
`revision`, `document_state` (a document status from the table below), and
`issues` (the number of diagnostic locations). List retained checks newest
first, including the latest if it exists. A revision selector that identifies
the current check returns the full view. An older check returns round identity,
`revision`, `documents`, and `document_issues` only. It cannot inherit current
approval, task counts, outcomes or next action.

A full view includes `round`, `workflow` (`standard` or `spec_driven`),
`stage`, `steps`, and `next`, plus `tasks` when the counts are known.
Spec-driven rounds include `format`
(1 or 2), `revision` when recorded, and `feature` once declared. The optional
`pull_request` carries `url` and `number`. The steps appear in order
Documents, Approval, Tasks and Delivery. Standard starts at Approval.
Each step has `id`, `state` and optional integer `done`, `total` and
`issues` counts. Before the plan is approved, the task counts are zero.
The task counts partition `total` into `done`, `ready`, `in_review`,
`in_progress`, `todo`, and `blocked`. `archived` counts tasks within that
total put away by Refresh. Tasks use verified round links. New Standard
rounds retain their PR and task links. Omit an unknown `pull_request`. Omit
`tasks`, history's `tasks_total`, and step counts when an older Standard
round has no recorded task data or a linked task's state is unavailable.
An approved, tracked Standard round with zero links has known zero counts
and shows `create_tasks`. A paired client receives at most
200 task rows. It marks a filtered board incomplete when fewer than
`total - archived` linked rows are available. This version uses the existing
board rows for filtering.
V2 keeps Tasks in progress until the recorded handoff for the approved revision
is dispatched. Creating a task during a partial handoff does not complete the step.
`done` is a board count. Delivery requires affirmative evidence for the
linked deliverables and a completed handoff when required.

An approved Standard round can stay `in_progress` with
`next: {"code":"none","who":"none"}` when its task counts are unknown and no
linked task is confirmed unfinished, or when at least one linked task exists
and every linked task is confirmed Done. A Done state retained in the Refresh
journal counts. Approval is complete in both cases, and Tasks is complete
once every linked task is confirmed Done. Delivery still awaits evidence.

Document rows have `id`, `state`, and optional repository-relative `path`.
Feature-specific paths are absent until the leader declares the feature.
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
Gap IDs can include a requirement/scenario pair such as `FR-001/AS-001`.

The daemon detects a moved PR head through the trusted host identity, including
while the PR is open, using the existing PR reads. A stale check holds approval. A verified approval with work
remaining shows progress or evidenced gaps. Ended, delivered and archived rounds
have `next.who: "none"` and terminal presentation. A cancelled round never
inherits approval. A V1 archive requires its verified receipt. The view omits the archive PR
number. An open response clears a head warning once it confirms the checked head
on the same repository's PR. Refresh preserves Planning history and its verifiable task links. The daemon reads
archived task state from the team's Refresh journal. A task detail can report both its
Planning round and the Refresh round that put it away. Archived task lists also
carry the Planning round when its link is known. Verified Converge evidence survives
Refresh when each missing link has an archived task in that team's journal.

## Presentation

| Stage | Label | Next code | Who | Next sentence |
| --- | --- | --- | --- | --- |
| `writing` | Writing | `write_plan` | `leader` | The leader is writing the plan. |
| `needs_changes` | Needs changes | `fix_documents` | `leader` | The leader fixes the document issues and checks again. |
| `waiting_owner` | Waiting for you | `review_plan` | `owner` | Review the plan and merge its pull request. |
| `needs_check` | Needs another check | `check_pr_head` | `leader` | The plan changed after it was checked. The leader checks the new commit. |
| `in_progress` | In progress | `create_tasks` | `leader` | The leader creates the tasks from the approved plan. |
| `in_progress` | In progress | `complete_tasks` | `team` | The team is working on this plan. |
| `in_progress` | In progress | `none` | `none` | |
| `gaps` | Delivery gaps | `close_gaps` | `team` | The team supplies the missing delivery evidence. |
| `delivered` | Delivered | `none` | `none` | The plan was delivered. |
| `ended` | Ended without approval | `none` | `none` | Planning ended without approval. |
| `archived` | Archived | `none` | `none` | The plan was archived. |

| Code family | English labels |
| --- | --- |
| Step ID | `documents` Documents, `approval` Approval, `tasks` Tasks, `delivery` Delivery |
| Step state | `done` Complete, `now` In progress, `problem` Needs attention, `waiting` Not started |
| Document state | `ready` Ready, `issues` Needs changes, `waiting` Waiting for another document, `not_checked` Not checked, `not_used` Not used, `missing` Missing, `unreadable` Unreadable |

| Stage or Next code | Vietnamese label or sentence |
| --- | --- |
| `writing` | Đang soạn |
| `needs_changes` | Cần chỉnh sửa |
| `waiting_owner` | Chờ bạn duyệt |
| `needs_check` | Cần kiểm tra lại |
| `in_progress` | Đang thực hiện |
| `gaps` | Thiếu bằng chứng bàn giao |
| `delivered` | Đã bàn giao |
| `ended` | Đã kết thúc khi chưa duyệt |
| `archived` | Đã lưu trữ |
| `write_plan` | Leader đang soạn kế hoạch. |
| `fix_documents` | Leader sửa các vấn đề trong tài liệu rồi kiểm tra lại. |
| `review_plan` | Duyệt kế hoạch và merge pull request. |
| `check_pr_head` | Kế hoạch đã thay đổi sau lần kiểm tra. Leader kiểm tra commit mới. |
| `create_tasks` | Leader tạo task từ kế hoạch đã duyệt. |
| `complete_tasks` | Nhóm đang thực hiện kế hoạch này. |
| `close_gaps` | Nhóm bổ sung bằng chứng bàn giao còn thiếu. |
| `none` | Hide the Next section during `in_progress` when there are no gaps. For closed rounds, use the terminal stage label. |

| Code family | Vietnamese labels |
| --- | --- |
| Step ID | `documents` Tài liệu, `approval` Phê duyệt, `tasks` Công việc, `delivery` Bàn giao |
| Step state | `done` Hoàn tất, `now` Đang thực hiện, `problem` Cần xử lý, `waiting` Chưa bắt đầu |
| Document state | `ready` Sẵn sàng, `issues` Cần chỉnh sửa, `waiting` Chờ tài liệu khác, `not_checked` Chưa kiểm tra, `not_used` Không sử dụng, `missing` Còn thiếu, `unreadable` Không đọc được |

For the Approval step, `waiting` during `needs_check` is “On hold”
(“Đang tạm giữ”), and `now` during `waiting_owner` is “Waiting for you”
(“Chờ bạn duyệt”).

Clients highlight the next line for `who: "owner"`. An `in_progress` round
with `next.code: "none"`, `next.who: "none"` and no gaps keeps its stage and
steps visible. Hide the entire Next section, including its sentence and action
button. Closed rounds display the
stage label and omit the action and progress indicators in the compact view.

| Error | English sentence | Vietnamese sentence |
| --- | --- | --- |
| `invalid_payload` | The Planning request is invalid. | Yêu cầu Planning không hợp lệ. |
| `team_not_found` | This team is unavailable. | Không tìm thấy nhóm này. |
| `planning_round_not_found` | This Planning round is unavailable. | Không tìm thấy vòng Planning này. |
| `planning_revision_not_found` | This Planning revision is unavailable. | Không tìm thấy bản kiểm tra Planning này. |
| `response_too_large` | There are too many Planning details to show. | Có quá nhiều chi tiết Planning để hiển thị. |

Validation and delivery explanations use controlled English sentences with
source locations in separate fields. Raw host errors and internal failure
codes are excluded from the view.

## Compatibility, authorization and bounds

The capability is `teams.planning_view/1`. Local and direct clients use the
capabilities declared by the engine. Over the relay clients use the machine's
active capabilities. A supporting relay always offers this capability and an
older relay drops it. Clients select the legacy view when the capability is
absent. The existing `teams.planning/1` capability still refers to Markdown
Planning.

On a supporting engine the paired team object in `team.list` and `team.get` always
includes `planning`. It is `{round, stage}` for a team with a Planning view
and null for a team without a round. Local directory and detail results carry
the same value in `planning_view` alongside the existing boolean `planning`.
Task rows add an optional `planning_round`
integer for verified associations. The Team revision advances on view changes,
including document checks, trusted PR changes and delivery evidence. A
Planning-view-only change leaves the settings, members, decision and unrelated
task revisions intact. The owner can still answer a decision, add a member or
change settings against the older revision when that command's target has
stayed the same.

Paired reads require `teams.read`. The only additional paired request fields
on `team.create` and `team.update` are `planning` (boolean),
`planning_workflow` (`standard` or `spec_driven`) and
`planning_sdd_version` (1 or 2, Spec-driven only). When opening Planning with
an explicit workflow, the adapter sets the existing local
`planning_mode: "pull_request"` internally. The paired schema omits
`planning_mode`. The daemon applies the existing local Planning conditions
and version validation. ADR 0116's `teams.write`, owner authorization,
catalog and settings revision fences and durable command replay still apply.
Approval and merge authority stay with the existing verified Git workflow.

All detailed fields travel in the sealed result and use ADR 0116's limits.
Use allowlisted fields, known diagnostic and gap text, safe relative document
paths and verified PR URLs. Keep raw validation, manifests, file contents,
local paths and other journal internals out of the projection. If a history
page must be shortened to fit, preserve order and the exclusive cursor. A
single value that cannot fit returns the size error. An older relay can refuse
an unrecognized read. Clients keep their existing Planning behavior in that case.
