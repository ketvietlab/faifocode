# Team Planning engine

Planning is a pull request from the leader
([ADR](decisions/2026-12-14-team-planning-by-pull-request.md)). The
`teams.planning_pr/1` capability selects this contract.

- **Opening.** The owner opens planning with `team.update {"planning": true}`
  (**Planning → New planning** on the Team board), or at creation with
  `planning: true` and `planning_mode: "pull_request"`. Planning needs a
  repository and an integration branch. Each planning gets the next number `n`;
  the team JSON carries `plan_pull_request` with `number`, `branch`
  (`team/<team-id>/plan-<n>`), `url`, `head_commit` and `merge_commit`.
- **The leader's checkout.** While planning is open, the leader's turns run in
  a checkout of the plan branch, made from the integration tip beside the
  repository (`<repo>-team-<id>-plan-<n>`). The engine never updates that
  branch. The leader writes the plan there (documents, ADRs, mocks, no product
  code) and commits it. The leader calls `team_planning_pr_preflight` with
  `number` (the integer `plan_pull_request.number` from `team_get`),
  `repository` (the full HTTPS URL) and the `head` and `base` branch names before
  pushing to `origin` and opening the pull request with those explicit arguments.
  A missing or malformed argument answers `invalid_payload` naming it; a
  well-formed `number` of another round answers `stale_revision`. The
  daemon checks the actual checkout, Git branch, both origin URLs and the history
  shared with the configured integration branch. Merge verification still checks
  the independently observed provider facts.
  `team_task_create` is refused with `team_planning`.
- **The board.** Tasks already started carry on. Tasks not yet started wait:
  they are neither assigned nor started, and assignments already queued are
  held.
- **Finding and watching the pull request.** The pull request monitor looks
  for a pull request from the plan branch, as for a task's branch, and records
  the first it finds. A closed pull request, or one whose head is not the plan
  branch or whose base is not the integration branch, is dropped and the
  monitor looks again.
- **The merge.** When the recorded pull request is merged with a full merge
  commit, planning ends: the engine records the head and merge commits, posts a
  `planning_ended` update, moves the leader back to its copy of the
  integration branch (leaving the plan checkout is allowed because its head is
  the merged head) and wakes the leader to split the plan into tasks that cite
  the pull request.
- **Changing the destination.** While PR Planning is open, the owner can use
  **Change repository**. Local `team.update` requires `planning_switch: true`,
  `expected_revision` from the team, the `repository` path and an optional
  `integration_branch`. The authenticated leader can use the same fields with
  `team_repository_set` and a reason for a clean switch. The new checkout is cut
  from the destination's existing `origin` integration ref before the team
  changes. The round number advances, the workflow format is retained, and its
  draft checks and approvals start fresh. The old branch, commits and worktree are
  retained. An open source PR must be closed before switching. Repeating the
  same destination records no change. Started tasks keep their scope, and tasks
  waiting to start use the new one. Paired-device permissions stay the same.
- **Carrying selected documents.** The owner may enter up to six relative paths
  to UTF-8 Markdown documents under `docs/`, `specs/` or `openspec/`. Each is
  limited to 24 KiB. Local `team.planning.repository.preview` takes the same
  destination and revision and the selected `documents` array. It returns the
  actual text and a `preview_id` bound to the source, destination, revision and
  bytes and the destination origin. Confirming sends those paths and that ID
  with the switch. A changed file or origin requires a fresh preview. Symlinks and existing destination files are
  refused. The copies are uncommitted and the daemon never pushes them.
- **Ending by hand.** The Team page warns that ending manually leaves the draft
  unapproved and forfeits automatic handoff. The owner can cancel, change the
  destination, or confirm `team.update {"planning": false}` against the displayed
  revision. A later merge of an ended round does not trigger handoff.

The shared Markdown plan of earlier engines is read-only. `team.plan.get` and
`team_plan_read` still return it; `team.plan.save` and `team_plan_write` answer
`plan_read_only`. A client that asks for `planning_mode: "document"` at creation
gets planning by pull request, without a document. When the team has
no repository, the document request creates the team without planning.

## Plan review before the merge

With a reviewer on the team, the leader calls `team_planning_review_offer` with `number`
(`plan_pull_request.number`) and `head_commit` (the pushed head of the plan's pull request) and shows the `plan_review` decision it returns. The owner
chooses **Request review** or **I'll review it myself**. A review is optional, never blocks
the merge, and its state is in the team's `plan_reviews` (`teams.plan_review/1`). See
[the decision](decisions/2026-12-29-team-plan-review.md) and the
[wire fixture](../tests/daemon/fixtures/team-plan-review-v1.json).

## Spec-driven PR Planning

The PR Planning contract accepts optional `planning_workflow` values `standard`
and `spec_driven`. The authenticated owner can select a workflow on
`team.create` with `planning: true` and `planning_mode: "pull_request"`,
or when `team.update` opens a new PR Planning round. Omitting the choice
opens Standard and retains `planning_workflow_preference`. An explicit
choice updates the preference. The round's workflow is fixed until it ends.
Standard does no SDD filesystem work. Desktop requires both
`teams.planning_pr/1` and `teams.planning_sdd/1` for its workflow picker
and progress panel. The daemon advertises the latter only after the complete
rollout. **New planning** starts with the team's saved choice. Cancel leaves
that choice intact. The Planning section shows the workflow of the displayed
round.

When the daemon also advertises `teams.planning_sdd/2`, the existing
Spec-driven choice opens a Spec Kit round with `planning_sdd_version: 2`.
The field is omitted for Standard and for older daemons. A saved workflow
preference selects the workflow, while the daemon fixes the format per round.
The desktop reads an existing round using its recorded format, including a
stored V2 round before the daemon advertises creation of new V2 rounds.

**Spec Kit history** on the Team page reads a round by number. Leave the
revision blank for the latest result of that round or enter a revision for
the exact historical check. Results include the specified feature, stages,
diagnostic locations and remedies, and separate approval, dispatch and
convergence statuses. The history body scrolls to keep long diagnostics and
their remedies accessible. While the detail response lacks handoff and
delivery evidence references, approval leaves dispatch awaiting evidence
and convergence pending unless the daemon reports gaps. V1 progress
continues to display the archive record.
The desktop uses the detail response from the daemon and does not open or
parse specification files. See the
[V2 request and response fixtures](../specs/001-team-spec-kit/contracts/profile.md#v2-request-and-read-fixtures).

### Desktop with the planning view

With `teams.planning_view/1` (and `teams.planning_pr/1`) the desktop draws the
Planning section from what the engine computed
([ADR](decisions/2026-12-28-planning-view-v1.md)): `planning_view` of the local
team says which round and stage there is, `team.planning.overview` answers the
card (four steps, one next step, documents, merged issues, gaps; the desktop
draws no next step for `close_gaps` and lists no gaps),
`team.planning.history` and `team.planning.round.get` fill **History**. The
desktop words the engine's codes and never derives a stage itself.

- The card is read again when the team's revision moves. A closed round is one
  line; a team that never planned makes no request.
- The accent box and the primary button appear only when the next step is the
  user's (`next.who` is `owner`). **Open plan PR** opens only a valid `https`
  URL. The badge and the Delivery step count what is not proven. A task that a
  team refresh archived is read with `team.task.get` and shown read-only.
- **Show on board** filters the Tasks table to the tasks whose
  `planning_round` is the card's round. It combines with the state filter and
  the chip below the heading clears it.
- **New planning** and the new-team form show Standard and Spec-driven as two
  cards and send the same fields as before.
- Without the capability the sections described above stay in use.

On the registered Planning branch, the authenticated leader declares one
`change_id` with `team_planning_sdd_declare`. Declaration and
`team_planning_sdd_check` require the round `number`, the
`expected_revision` from `plan_sdd`, and the exact `head_commit`. Checks
read committed files at that head and return artifact presence, validity,
dependency blocking and path diagnostics. Check again after committing
changes. `team_planning_sdd_status` reads the current record by number and
revision. These tools do not create tasks. The local owner can read an older
record with `team.planning.sdd.get` by `team_id` and `number`. The reply
contains `sdd.number`, `sdd.revision`, and `sdd.head` for the requested
round. Optional `expected_revision` fences the read and returns
`stale_revision` on a mismatch. A completed check stores bounded
`sdd.validation` in the round journal, with document status and diagnostics
at relative paths and one-based lines (zero for file-level diagnostics).
Detailed validation stays out of `team.get` and the team directory summary.
An older journal can have a round without saved validation.

For Spec Kit V2, a checked deliverable graph can include `validation.dependency_advice`.
Planning shows the longest prerequisite chain by group count, groups that are ready
before dispatch, and the number of distinct lanes those groups can start on. High-impact
prerequisites show their direct dependents and the additional groups they block indirectly.
The advice belongs to the round, revision and exact head of that check. It reaches the
leader in the check response and the owner through `team.planning.sdd.get`. Older checks
without advice stay readable. See the [dependency advice decision](decisions/2026-12-28-planning-dependency-advice.md).

The optional `sdd.archive` record has `state` (`pending`, `in_progress`,
`conflict`, or `archived`), and can include `task_id`, `pull_request`,
`merge_commit`, and a relative `path`. The top-level `sdd.revision` and
`sdd.merge_commit` still identify the Planning approval. Desktop displays
archive completion only when both states are `archived` and the archive
record carries the verified evidence. The daemon records both states
atomically after verifying the archive PR and its resulting tree.

The local owner sends `team.planning.sdd.archive.create` with `team_id`,
`number`, `expected_revision`, and the approved `merge_commit`. Replaying
the request returns the same `task_id`. Creation waits for verified merges
and current exact-head acceptance on every deliverable in the verified
handoff manifest. If a handoff was interrupted, replay it to finish the task
links before requesting the archive. Start the resulting task
through the Team board, then invoke `team.planning.sdd.archive.prepare` with
`team_id` and `task_id` while its checkout is idle. The reply includes the
pinned `base_commit` and relative archive `path`. Commit the generated
changes and submit the separate PR through the normal Team review policy.

A conflicting base requires an update onto integration and review of the new
head. Retry interrupted writes at the pinned base. If the daemon reports
unexpected worktree contents, preserve them and reconcile before retrying.
Archive verification compares the committed spec and archived artifacts on
the PR and the host's exact merge commit. Only that merge can set the state
to `archived`.

The owner approves by merging the Planning PR. The monitor verifies the
pinned repository, non-fork source, PR URL, branch, destination, and
checked head. It reads the host's exact merge commit and checks that artifact
and baseline object IDs and modes match the checked head, including null
entries for absent baseline specs. An unavailable object or a changed
snapshot leaves Planning open. A retry addresses the same revision while
that host fact still applies. The verified merge and its source record commit
in the same journal transaction. Older round records survive workflow changes.
An approved change is reserved until archive. A PR closed without merge
leaves the round open. Ending manually or using `planning_cancel: true`
with `planning: false` closes the round without recording approval and
releases the change reservation. Cancellation records a separate update and
leaves the draft without a leader handoff.

### Recovering a manually ended round

In **Planning → History**, select the ended Spec-driven round and choose
**Recover merged pull request**. Enter the merged GitHub PR URL and verify the
source. The round detail marks manually ended Spec-driven rounds as recovery
candidates. The engine checks the recorded repository and integration branch, the
host's non-fork merge, the checked head, and the artifact and baseline snapshots.
The preview names the actual source and destination branches, checked head and
merge commit. An older source branch name is allowed when the repository, base,
head and snapshots still verify and the owner confirms that source.

Select an existing task by ID for each matching deliverable. Matching checks
scope, lane, title, steps and criteria. Confirmation also checks prerequisite
links. Where there is no existing task, choose **No existing task**. Resolve
duplicate, unavailable or changed matches before retrying. Confirmation records
the verified approval and task links together, preserving the manual-end history
and the tasks' existing states. Neither preview nor confirmation creates tasks.
Recovery requires the successful check saved when the round was manually
ended. A declaration or a legacy end without this evidence requires a new check
and approval.
If the current round's team repository or integration branch has changed,
restore the recorded scope before recovering it, or check and approve a new
round in the intended scope.

The local owner can explicitly hand off a recovered historical round by its
number, revision and verified merge after active Planning ends. The original
round retains the task links and convergence records. If a matching task
appears after recovery confirmation, handoff reports its ID and deliverable
before creating any work. Resolve the board conflict before retrying handoff.

The local owner commands are `team.planning.sdd.recover.preview` with
`team_id`, `round`, and `pull_request`, and `team.planning.sdd.recover` with
the same fields plus `preview_id` and `choices` (deliverable ID to task ID,
or null). The engine verifies the source again on confirmation. Preview and
confirmation return `team_deleting` while team deletion is in progress, including
when deletion starts during verification. If the round, task board or source
changed, request another preview. If repository or
snapshot evidence is missing, open a new round in the intended repository,
check its exact head and approve that PR. A cancelled round stays cancelled.

### Implementation handoff

Independent work discovered after a Spec Kit V2 approval can reference that
round without entering its implementation handoff. In New task, select
**Relate to approved Spec Kit work**. Supply a stable source ID, a reason, the
approved round and revision, and an optional deliverable ID. For work in
another repository, provide its main checkout. The daemon checks its
repository before creating the task. The agent tool `team_task_create` and
the local `team.task.create` command accept the same fields under
`sdd_follow_up`: `id`, `reason`, `kind`, `round`, `revision`, and optional
`deliverable`. The kinds are `independent` and `cross_repository`.
The source ID is unique within the team. The desktop offers follow-up creation
when the daemon advertises `teams.sdd_follow_up/1`. A follow-up keeps its
repository and integration branch from creation, including before it has a
branch. Folding it into another task carries the source record and its original
task ID to the destination, so the source ID stays reserved. Follow-up tasks
use the ordinary task lifecycle. Their provenance grants no requirement or
delivery credit.
Propose changes to approved requirements through Planning.

To propose an amendment, start another Spec Kit V2 Planning round on the
same repository and integration branch after the earlier handoff completes.
If an amendment draft was opened early, end the draft and retry the earlier
approved handoff as the local owner using that round's approval identity.
An ordinary historical retry requires the team still to use the approval's
repository and integration branch.
The leader declares a new feature ID with `amends_round` and `amends_revision`
on `team_planning_sdd_declare`.
The new feature describes the resulting scope. On check, the daemon reads the
earlier approved merge and compares it with the exact proposed HEAD. Planning
shows added, changed and removed requirements, scenarios, outcomes and groups,
including dependency changes and links to earlier board tasks. A verified
merge of the checked PR authorizes the amendment. The earlier approval
continues to be available in Planning History.

Handoff retains the existing task IDs for unchanged groups. Replacements get
fresh criteria and their own delivery evidence. If a prerequisite is replaced,
its dependents use the new mapping. A new group can depend on an inherited
Done task that has moved to history. The daemon checks the archived Done
record when it evaluates acceptance, merge and Converge. A removed group leaves the current
convergence scope and its earlier task remains on the board or in history.
The preview identifies the affected task. It does not retire an active task.
The leader may propose `amends_bindings` when declaring an amendment to link a
new or changed group to an explicit board task. A declaration that includes
bindings needs a valid proposed snapshot at its declared HEAD. The daemon
validates group names, distinct task IDs and the presence of each target on
the active board again on check and on approval.
The preview shows each proposed link. Handoff accepts it only when the task is
unused and its
repository, lane, criteria, steps and prerequisites match the approved work.

For Spec Kit V2, recording a verified merge also records the handoff request
for that repository, round, revision and merge commit. The daemon begins the
handoff using the Planning leader's existing authority when
`leader_writes_requirements` permits it. If the setting is off, the local
owner selects **Confirm handoff** in Planning on the team host. A stopped
daemon resumes a request that is still pending. Older approvals, historical
rounds and approvals recorded through recovery do not acquire an automatic
request. A current approved recovery can use the explicit command after the
owner has reconciled the source and task mapping.

Use **Retry handoff** in Planning after resolving the displayed error.
The equivalent local owner command is `team.planning.sdd.handoff` with
`team_id`, the current round `number`, `expected_revision`, the verified
`merge_commit` and `planning_sdd_version: 2`. An authorized Planning leader
can still use `team_planning_sdd_handoff` with the round fields. V1 uses
explicit handoff with `planning_sdd_version` omitted or set to `1`. The
daemon authenticates the caller and rechecks the approval, origin, source
blobs and developer lanes before it creates or assigns work. Daemon hello advertises
`teams.planning_sdd/2` to clients that negotiate features. Clients that
only support V1 continue to send the V1 form.

The validator produces a stable dependency order and enforces the Team
limits of 12 steps and 20 criteria per task. The journal stores each task and
its source links in one transaction, under the team's approved repository,
change and merge commit. Replay uses the recorded deliverable links and the
existing assignment outbox. For V2, each annotated group maps to one task,
its source items become ordered steps with their Accept criteria, and a final
Verify adds a verification step. The links retain each source task ID, story,
FR/AS pair and source location under the approved feature and round.
The daemon stores the verified checkout commit with each V2 task link. A
delayed worktree creation uses that commit even if the integration ref moves.
A conflict with the saved mapping requires owner reconciliation. Once corrected,
retry the same handoff. Already linked tasks retain their IDs. Incomplete or
cancelled plans are ineligible.

Both developer and reviewer briefings include the exact merge commit,
checklist path, dependencies and bounded scenario excerpts with Git commands
for the full files. The journal keeps the same source links across reset,
provider changes and daemon restarts. V2 briefings include the feature path,
source task and story IDs, and coverage for each step. Longer coverage lists
reference the exact checklist line. Repository text supplies
context only.
V1 implementation tasks leave the checklist for the archive task. V2 Converge
checks the approved group mapping, all recorded criteria, sealed acceptance and
the daemon's verified merge receipt for each delivered task. A linked task keeps
the mapping while its lane, prerequisites and approved steps and criteria are
unchanged. The team may change its title and description and add steps and
criteria after the approved ones, and every added criterion must be met too.
Retrying a handoff and recovery still require the exact approved task. Multiple groups
that cover the same scenario must all supply evidence. Dispatch and convergence
are projected only in owner Planning detail, with the approval revision and
merge commit. The summary carries a convergence revision so a Team page can
refresh owner detail when evidence changes. Delivery gaps identify the source IDs and the remediation the
owner should consider. A new Planning round keeps earlier approvals and evidence
available in history. Reconciliation adds no tasks, commits or archive PRs.

## Shared Markdown plan (read-only)

Earlier engines kept one Markdown plan per team in the private team journal,
opened from **Planning → Open plan** and written with `team_plan_write`
(`teams.plan_document/1`, [ADR](decisions/2026-12-12-team-plan-document.md)).
On upgrade, teams recorded by earlier engines keep that document for reading.
The engine dismisses open first-plan prompts and restores delivery of
assignments held solely by Planning. It keeps task owners, dependencies, and
ordinary task states. A read can recover the latest committed Markdown from an
older round when that artifact is available. The old round history and Git refs
remain available for inspection.

## Compatibility workflow for Planning rounds

The following contract applies to teams explicitly created through older
clients using the previous Planning protocol. See
[Shared Markdown plan](decisions/2026-12-12-team-plan-document.md) for the
current workflow and [Planning first](decisions/2026-12-09-team-planning-first.md)
for the earlier design.

## Identity and artifact

Each round has a daemon-generated UUID scoped to its team and a monotonic display number.
The UUID, not the daemon-local team number alone, separates Git refs even across independent
daemons sharing a repository. A round pins the registered repository identity, integration
branch and base commit. The branch is `team/<team-id>/planning/<round-id>` and the sole plan
body is English Markdown at `docs/team-plans/<round-id>.md`. Atlas and decisions are optional
references, never approvals. Team storage holds metadata and history, not the Markdown body.

The daemon registers a linked worktree for that exact branch and repository and verifies its
ownership on reuse. A local-only draft can continue without a hosted origin. Before finalization,
a fresh leader turn can pin the first matching fetch and push origin whose Integration
history contains the draft's pinned base. A later origin cannot replace an existing pin. Do not substitute the user's checkout, accept caller-supplied paths, or
sync this branch as the coordination branch. An active turn keeps its checkout. A managed
authoring command writes only the regular artifact file, with no traversal or symbolic links
in its path. Planning does not grant a leader general write access to the repository.
Before publication and merge, verify a single-parent chain from the pinned base and the full tree delta of
every commit, not a filtered file list or just the final tree. Reject product-code changes, gitlinks, symlinks, binary or oversized content and
detected secrets, host-local paths and transcript material. Artifact hygiene is not a claim
that a detector recognizes every possible encoding of sensitive data.

## Lifecycle and authority

| State | Transition and authority |
| --- | --- |
| `empty`, `draft` | The owner opts in at team creation or explicitly opens a new round. The leader authors the plan in its registered round. The daemon records the verified commit as a new plan revision. |
| `waiting_owner` | The leader presents the revision. The owner reads the exact plan, resolves running-task impacts and locks the scope. |
| `approved` | Owner scope is locked for the exact revision. The owner can finalize it. |
| `merging`, `merge_failed` | The daemon publishes and verifies the plan PR and checks the merge. Host failure/offline remains retryable. A closed PR, edited head, different base or mismatched repository does not complete the round. |
| `merged` | Trusted host facts confirm that exact PR/head merged into integration. The daemon closes the round, returns the leader to coordination when safe, and wakes the leader to publish task changes without scheduling them. |

Owner scope is bound to round identity and plan revision. Editing the commit, scope, or
impact invalidates the lock. Only authenticated local owner commands can finalize or retry
a plan merge. Agent sessions can write and present the plan. Implementation task review
and merge policy apply to tasks after Planning. Older rounds waiting for a reviewer resume
from the existing owner lock if it matches. Rounds that previously received changes
requested require a new owner lock. Prior findings remain in history. Pending independent
Planning review messages are retired on delivery.

The host adapter publishes only the validated Planning commit, with no force push, to the
pinned origin and opens or reuses the PR for that round's branch. Both the PR base and head
repositories must match the pinned origin. Each authorized merge or retry reads the exact
PR from the host. If it is open and its repository, source branch, accepted head and
pinned integration target still match, the daemon requests the normal GitHub PR merge,
passing the accepted SHA as the head precondition. GitHub still applies its merge rules.
After publication or preflight, the daemon rechecks the active round and owner lock,
records the verified PR identity, and reads the host once more just before submission.
The team cannot be deleted while submission is in flight.
The daemon reads the PR again after the request, even when the request fails or times out.
Only matching merged host facts (including a merge commit) complete the round. A retry
that already sees those facts does not send a second mutation.

GitHub's [PR merge API](https://docs.github.com/en/rest/pulls/pulls#merge-a-pull-request)
does not provide an atomic base-branch precondition. The fresh reads detect visible changes
but cannot rule out a retarget during the request or undo a wrong-target merge. If the
preflight finds a different target, the daemon sends no mutation. If the follow-up reads
a different target, it records that a request was attempted and what the host returned.
Neither case completes the round or releases tasks. The daemon never retargets a PR,
accepts the changed destination, or falls back to an operation that bypasses PR rules.

An opened round records which tasks have already started. Their existing work, review/fix
and merge can finish in the old scope. Unstarted work cannot be assigned or started during
Planning. Proposed changes affecting running work require a separate owner decision bound
to the round and revision. No impact decision rewrites the already-running work silently.
After a verified merge, new or updated implementation tasks cite the merged round and
plan revision. New tasks wait for an owner start instruction. A later round neither reuses
the old branch nor rewrites older task references.

## Local wire and agent tools

Advertise `teams.planning/1` in `daemon.hello` only with the complete local contract.
An aware client creating a team sends `planning_mode: "rounds"` alongside the `planning`
checkbox. Clients omitting this marker retain the legacy flag behavior. A managed author
turn is read-only in Codex or Claude, regardless of the conversation's general permission.
The separately authorized plan tool commits only the round Markdown. Other providers do not
start managed authoring turns until their protective execution profiles are supported.
`team.get` and `team.changed` carry `planning_round` (current round or null) and
`last_merged_plan` (bounded reference or null). A round summary includes `id`, `number`,
`state`, `revision`, `path`, `commit`, `branch`, `integration_branch`,
PR reference, owner scope lock, the task IDs that retain their prior
scope, impact status, and recovery status. It never
contains plan Markdown, Git command output, unbounded findings, or an internal auth token.
In active team snapshots (`team.get`, `team.list`, and `team.changed`), a
`merging` round also reports `merge_recovery_available`. This runtime flag is
true only when there is no live Planning host operation, as after a daemon
restart with a persisted merge intent. It is not a permission or a merge
result. The owner retry still requires live approval and fresh host checks.
Clients that do not receive this flag cannot infer recovery from `merging`.
After a verified merge, the team snapshot can include `planning_handoff` with
`preparing`, `held`, `notified`, or `failed`. This is read from the durable
merge notification and can advance between team revisions. The desktop shows the
handoff in the board and animates the team header while finalizing or preparing.
`team.planning.list` pages summaries newest first using an exclusive `before_number`.
`team.planning.get` reads a round and its bounded latest audit page. Historical artifacts
open from the recorded commit, not whichever branch is checked out today.
`team.planning.artifact.get` takes the round ID and expected revision and returns
`path`, `commit`, `repository`, `markdown` and `read_only: true`. The repository is
the round's recorded repository, not the current team setting. The desktop Planning
panel retains workflow actions and the plan PR link. The local leader conversation
also shows **Open Plan** for the current committed revision. It reads the recorded
commit through the artifact endpoint. Once the leader presents that revision, the
owner can resolve affected running tasks, use **Lock**, then choose **Finalize Plan**
in the conversation. Both surfaces use the same owner commands and revision checks.
The optional `decision_id`
filter on `team.decision.list` reads just the named record within the team.

| Local command | Agent tool | Action |
| --- | --- | --- |
| `team.planning.start` | — | Owner starts or reopens a round. |
| `team.planning.scope` | — | Owner locks the presented revision. |
| `team.planning.impact` | — | Owner records the decision for an affected running task. |
| `team.planning.release` | — | Owner releases one unstarted task against the latest merged round. |
| — | `team_planning_prepare` | Leader resumes or retries registration of the round checkout. |
| — | `team_planning_write` | Leader writes the Markdown artifact through the managed path. |
| — | `team_planning_present` | Leader presents the committed artifact for owner scope. |
| — | `team_planning_read` | Leader reads the exact commit without storing the Markdown in the Team journal. |
| `team.planning.merge` | — | Owner finalizes or retries the head-fenced merge. |

There is no force-end command for a managed round. Merge confirmation performs completion.
`team_planning_present` optionally names `affected_tasks`. For each one the owner sends
`task_id` and `decision` (`keep` or `apply`) to `team.planning.impact` before locking scope.
The operation does not edit the task. After the plan merges, an authorized task update can
bind `planning_round_id` and `planning_revision` to the new plan before changing an affected
task with an `apply` decision. Old tasks otherwise keep their previous plan references.
If a continuing task was omitted at presentation, the latest merged plan exposes it
in `impact_options` while it is still eligible. The owner can use the same
`team.planning.impact` command from the board against that merged revision. An
`apply` decision queues a durable message to the leader. Recording a decision
does not change the task's scope, state, assignee, or release.

After Planning, the leader can edit only `depends_on` without rebinding the task
to the merged plan. The change is audited with the previous and new dependencies.
An explicit owner decision to keep the task's scope still applies, and combined
edits to scope still require the normal Planning authorization. When the last
dependency clears, an assigned, dependency-blocked task gets one durable resume
message in its existing checkout. The message waits while the developer has another
task in progress. The developer checks any remaining blocker and re-enters In
progress through the normal transition. External and review blockers retain their
own resolution flow.

`team.planning.release` takes the merged round ID, revision and one `task_id`. This is an
owner start instruction, not an agent decision or a new assignment. When the task already
has an owner, the release and its assignment delivery intent are saved together. Direct
assignment saves ownership, release and delivery in the same transaction. The durable
assignment stays queued if the broker cannot record it, its prerequisites are
open or the developer is busy. Each lane can progress independently. The
outbox checks eligibility again before moving the conversation and before
delivery, and retains the checkout binding until the broker acknowledges the
message. Spec Kit Planning lists pending deliveries and their reasons separately
from convergence evidence. An assignment waiting for its lane also yields in
the broker, so a prerequisite assignment or a reply about work already in
progress can reach the developer. The outbox checks the lane again after
asynchronous Git inspection, before saving a checkout switch. A queued
assignment supplies the wake when its task's dependencies clear. An assignment
the broker has already delivered can remain briefly in the outbox while it
awaits cleanup. A dependency-blocked task still receives its resume in that case.
While the team is being deleted, approved handoffs and queued assignments
wait. If deletion fails, the engine resumes from the saved handoff and
outbox entries.
A verified
Planning merge replaces the legacy first-plan gate without releasing tasks held by that
round. The owner can assign a held task directly once the round is merged. A task created
after that merge is linked to the merged revision and is immediately assignable by the
leader. When loading earlier board data, the Engine can recover this eligibility for
unassigned tasks whose creation is recorded after the exact merge in the team journal.
A later round holds every task that has not begun work, including previously queued deliveries.
The existing `team.changed` revision and Team Updates announce transitions.
A verified merge durably queues the leader's next Planning message with its round and
revision. Replay does not queue a second message. A successful mutation returns the
updated summary. With no advertised capability, desktop keeps using
the legacy flag/banner flow. On a newer daemon a legacy `planning:false` cannot end a
managed active round. The existing paired-device contract is unchanged and does not offer
new commands or fields for Planning.

Use existing wire conventions for `team_id`. Managed mutations require the current
`round_id` and `expected_revision` (a nonnegative integer), except `start`, which uses
`expected_team_revision`. `request_id` is an opaque bounded client idempotency key. Same
authenticated caller, command, key and payload replays the recorded outcome without another
PR, audit entry or wake. Reusing a key with different input is a conflict. Reject
wrong JSON types before side effects (`invalid_payload`), stale fences (`stale_revision`),
wrong actors (`forbidden`), invalid state (`planning_conflict`), and blocked worktree or
host operations with actionable retry state. The host still rechecks the exact revision
after asynchronous work before applying results.
Release is idempotent by task and latest merged round and does not require a request key.
The current round retains the latest 64 authoring and 64 phase mutation receipts.

### Desktop examples

The following are local command payloads after `daemon.hello` advertises `teams.planning/1`.
The round identifier and revisions here are fixture values. Read fresh values from `team.get`.

```json
{"message_type":"team.planning.start","payload":{"team_id":"42","expected_team_revision":7,"request_id":"reopen-plan-1"}}
{"message_type":"team.planning.scope","payload":{"team_id":"42","round_id":"cd25d867-8d41-4026-b1ff-8f0bd1562e61","expected_revision":1,"request_id":"scope-1","approved":true}}
{"message_type":"team.planning.get","payload":{"team_id":"42","round_id":"cd25d867-8d41-4026-b1ff-8f0bd1562e61","limit":10}}
{"message_type":"team.planning.artifact.get","payload":{"team_id":"42","round_id":"cd25d867-8d41-4026-b1ff-8f0bd1562e61","expected_revision":1}}
{"message_type":"team.planning.merge","payload":{"team_id":"42","round_id":"cd25d867-8d41-4026-b1ff-8f0bd1562e61","expected_revision":1,"request_id":"owner-merge-retry-2"}}
{"message_type":"team.planning.release","payload":{"team_id":"42","round_id":"cd25d867-8d41-4026-b1ff-8f0bd1562e61","expected_revision":1,"task_id":"T-4"}}
```

An owner scope lock does not authorize an agent to finalize a plan.
Desktop can display `merge_failed` with the retry command and use read-only history after
the checkout is removed. A nonempty `merge_block` with `code: "target_changed"` calls for
an owner prompt. It includes `pull_request`, `expected_base`, `actual_base`, `host_state`,
`host_merge_commit` and `merge_requested`. For an open PR, offer **Open PR to restore
the target, then retry** and **Keep waiting** (no mutation). Retry uses a fresh request ID
after a completed failure and runs fresh preflight checks. If the PR was reported merged
into the wrong branch, show the observed merge and offer **Open PR to investigate** or
**Keep waiting**. There is no retry or automatic reconciliation of that recorded wrong
merge. Editing and approving another draft does not clear the hold on the same PR.
Paired-device screens do not show this capability.

## Shared Planning view

[Planning view v1](decisions/2026-12-28-planning-view-v1.md) defines the
daemon projection for local and paired clients alongside the detailed local
SDD read. It uses saved checks, trusted PR observations and verified task
associations. Revision history exposes the documents from the selected check.
When splitting a verified Standard plan, the leader cites the full plan PR URL
as a separate token in the task description. The daemon records the association
for newly created tasks in that plan's repository and integration branch.

## Persistence and recovery

Persist round transitions, current scope lock, verified PR identity, effect intent and
bounded replay records with the team mutation. Plan text stays in Git. Restart resumes
from recorded state and verifies the live checkout/PR instead of assuming an in-flight
effect succeeded. A recorded, verified merge attests to the exact published Planning
head even when the local clone does not track the remote Planning ref. Cleanup uses the existing linked-worktree safety checks and never forces
removal of dirty, busy, unpublished or unowned worktrees. Treat repository and integration
changes as conflicts while an active round pins them.
A Planning assignment or handover stays in the durable outbox if the task's checkout
cannot be confirmed. A checkout whose folder is gone (deleted, or on a volume that is not
mounted) is not waited for: the message is withdrawn with a `worktree_missing` note on the
task, a task its owner has not started loses its owner so it can be assigned again once the
worktree is restored, and the leader is told. A handover saves its delivery binding with the
ownership change.
The outbox keeps the exact message-to-task binding until the broker consumes or rejects it.
Just before dispatch, a Git worker confirms that the registered worktree is on the task's
branch. A different branch or detached HEAD keeps the message pending without switching Git
branches. The broker claims the message for one automatic turn, never bundled into a manual
turn or a turn for another task. After restart it retries a claim with no journaled turn input
and acknowledges a claim whose input is already present without opening another turn.

A stored legacy `planning:true` without a round stays in the legacy workflow and does not
invent a review, PR or approval. Opting into the new contract creates an empty round and
does not import conversation text. Stored teams with Planning off read unchanged. Once
a managed round exists, the compatibility boolean is a projection of its active state;
legacy mutation never bypasses the managed gate.
