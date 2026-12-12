# Team Planning engine

This is the backend contract for the approved [Qt Planning mock](../mockups/qt/team-planning.md).
It extends [Planning first](decisions/2026-12-09-team-planning-first.md) and
[Agent Teams](decisions/0114-agent-teams.md). Planning is a team phase, not a synthetic
task, a task review, or an idle conversation that needs a nudge.

## Identity and artifact

Each round has a daemon-generated UUID scoped to its team and a monotonic display number.
The UUID, not the daemon-local team number alone, separates Git refs even across independent
daemons sharing a repository. A round pins the registered repository identity, integration
branch and base commit. The branch is `team/<team-id>/planning/<round-id>` and the sole plan
body is English Markdown at `docs/team-plans/<round-id>.md`. Atlas and decisions are optional
references, never approvals. Team storage holds metadata and history, not the Markdown body.

The daemon registers a linked worktree for that exact branch and repository and verifies its
ownership on reuse. A local-only draft can continue without a hosted origin. Before review,
a fresh leader turn can pin the first matching fetch and push origin whose Integration
history contains the draft's pinned base. A later origin cannot replace an existing pin. Do not substitute the user's checkout, accept caller-supplied paths, or
sync this branch as the coordination branch. An active turn keeps its checkout. A managed
authoring command writes only the regular artifact file, with no traversal or symbolic links
in its path. Planning does not grant a leader general write access to the repository.
Before review and merge, verify a single-parent chain from the pinned base and the full tree delta of
every commit, not a filtered file list or just the final tree. Reject product-code changes, gitlinks, symlinks, binary or oversized content and
detected secrets, host-local paths and transcript material. Artifact hygiene is not a claim
that a detector recognizes every possible encoding of sensitive data.

## Lifecycle and authority

| State | Transition and authority |
| --- | --- |
| `empty`, `draft` | The owner opts in at team creation or explicitly opens a new round. The leader authors the plan in its registered round. The daemon records the verified commit as a new plan revision. |
| `waiting_owner` | The leader presents the revision. The owner locks scope for that revision and resolves any running-task impact. |
| `waiting_review` | The host confirms a plan PR from the registered branch into the pinned integration branch, at that exact commit. A team reviewer distinct from the author receives a Planning-specific review request. |
| `changes_requested` | The assigned reviewer records findings for the request. The leader revises and presents the replacement, which needs a fresh owner lock and independent review. The team's review-pass limit applies to the round, not to each edit. |
| `approved` | Current owner lock and reviewer pass both match the plan revision and PR head. The team's merge policy determines whether the leader can request merge or the owner has to authorize it. |
| `merging`, `merge_failed` | The daemon checks the merge. Host failure/offline remains retryable. A closed PR, edited head, different base or mismatched repository does not complete the round. |
| `merged` | Trusted host facts confirm that exact PR/head merged into integration. The daemon closes the round, returns the leader to coordination when safe, and wakes the leader to publish task changes without scheduling them. |

Editing the commit, scope, or impact invalidates the old grants. A grant is bound to round
identity and plan revision. Review and merge additionally bind repository, PR, base, branch,
and head. Changing the reviewer or PR cannot transfer the old verdict. No caller supplies
its own role or a host receipt as proof. Local desktop commands use the authenticated owner
path, while agent calls derive the caller from the invoking session. A review pass cannot
act as owner scope or waive the merge policy, and a PR link or local ancestry alone is not
proof of a host-verified merge.

The host adapter publishes only the validated Planning commit, with no force push, to the
pinned origin and opens or reuses the PR for that round's branch. Both the PR base and head
repositories must match the pinned origin. Each authorized merge or retry reads the exact
PR from the host. If it is open and its repository, source branch, accepted head and
pinned integration target still match, the daemon requests the normal GitHub PR merge,
passing the accepted SHA as the head precondition. GitHub still applies its merge rules.
After the initial host read, live local approval, reviewer membership and actor permissions
are checked again. The daemon holds those permissions stable during submission and reads
the host once more just before attempting the mutation.
Reviewer removal or conversation deletion is refused during that submission. If permission
changed during the first read, a confirmed target change is still recorded without a mutation.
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
`state`, `revision`, `path`, `commit`, `branch`, `integration_branch`, reviewer identity,
PR reference, scope lock and reviewer status, the task IDs that retain their prior
scope, impact status, and recovery status. It never
contains plan Markdown, Git command output, unbounded findings, or an internal auth token.
In active team snapshots (`team.get`, `team.list`, and `team.changed`), a
`merging` round also reports `merge_recovery_available`. This runtime flag is
true only when there is no live Planning host operation, as after a daemon
restart with a persisted merge intent. It is not a permission or a merge
result. The owner retry still requires live approval and fresh host checks.
Clients that do not receive this flag cannot infer recovery from `merging`.
`team.planning.list` pages summaries newest first using an exclusive `before_number`.
`team.planning.get` reads a round and its bounded latest audit page. Historical artifacts
open from the recorded commit, not whichever branch is checked out today.
`team.planning.artifact.get` takes the round ID and expected revision and returns
`path`, `commit`, `repository`, `markdown` and `read_only: true`. The repository is
the round's recorded repository, not the current team setting. The desktop Planning
panel retains workflow actions and the plan PR link. The local leader conversation
also shows **Open Plan** for the current committed revision. It reads the recorded
commit through the artifact endpoint. Once the leader presents that revision, the
owner can resolve affected running tasks and use **Lock** in the conversation. The
buttons use the same owner commands and revision checks as the team page.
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
| — | `team_planning_review` | Leader requests independent review of the verified plan PR. |
| — | `team_planning_read` | Leader or assigned reviewer reads the exact commit without storing the Markdown in the Team journal. |
| — | `team_planning_verdict` | Assigned reviewer records a verdict and findings for the daemon-issued review request. |
| `team.planning.merge` | `team_planning_merge` | Owner, or leader under merge policy, requests or retries the head-fenced merge. Only the owner may retry after a target change. |

There is no force-end command for a managed round. Merge confirmation performs completion.
`team_planning_present` optionally names `affected_tasks`. For each one the owner sends
`task_id` and `decision` (`keep` or `apply`) to `team.planning.impact` before locking scope.
The operation does not edit the task. After the plan merges, an authorized task update can
bind `planning_round_id` and `planning_revision` to the new plan before changing an affected
task with an `apply` decision. Old tasks otherwise keep their previous plan references.
`team.planning.release` takes the merged round ID, revision and one `task_id`. This is an
owner start instruction, not an agent decision or a new assignment. When the task already
has an owner, the release and its assignment delivery intent are saved together. Direct
assignment saves ownership, release and delivery in the same transaction. The durable
assignment stays queued if the broker cannot record it. A verified
Planning merge replaces the legacy first-plan gate without releasing any task. An owner can also
assign the specific task directly once the round is merged. A later round holds every task
that has not begun work, including previously queued deliveries.
The existing `team.changed` revision and Team Updates announce transitions. A new
owner lock and the assigned reviewer's verdict each save a message for the leader in
the same transaction as the phase change. The verdict message includes the exact
revision and reviewer findings. Delivery uses the team outbox and respects its
pause and turn limits. Replaying a recorded action does not queue a second message. A successful
mutation returns the updated summary. With no advertised capability, desktop keeps using
the legacy flag/banner flow. On a newer daemon a legacy `planning:false` cannot end a
managed active round. The existing paired-device contract is unchanged and does not offer
new commands or fields for Planning.

Use existing wire conventions for `team_id`. Managed mutations require the current
`round_id` and `expected_revision` (a nonnegative integer), except `start`, which uses
`expected_team_revision`. `request_id` is an opaque bounded client idempotency key. Same
authenticated caller, command, key and payload replays the recorded outcome without another
PR, verdict, audit entry or wake. Reusing a key with different input is a conflict. Reject
wrong JSON types before side effects (`invalid_payload`), stale fences (`stale_revision`),
wrong actors (`forbidden`), invalid state (`planning_conflict`), and blocked worktree or
host operations with actionable retry state. The host still rechecks the exact revision
after asynchronous work before applying results.
Release is idempotent by task and latest merged round and does not require a request key.
The current round retains the latest 64 authoring and 64 phase mutation receipts. A
finished review request that could not deliver a verdict can be retried with a new request
key without starting a second concurrent review or consuming another pass.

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

An owner scope lock is not a merge grant for an agent when the merge policy is `user`.
Desktop can display `merge_failed` with the retry command and use read-only history after
the checkout is removed. A nonempty `merge_block` with `code: "target_changed"` calls for
an owner prompt. It includes `pull_request`, `expected_base`, `actual_base`, `host_state`,
`host_merge_commit` and `merge_requested`. For an open PR, offer **Open PR to restore
the target, then retry** and **Keep waiting** (no mutation). Retry uses a fresh request ID
after a completed failure and runs fresh preflight checks. If the PR was reported merged
into the wrong branch, show the observed merge and offer **Open PR to investigate** or
**Keep waiting**. There is no retry or automatic reconciliation of that recorded wrong
merge. Editing and approving another draft does not clear the hold on the same PR.
Paired-device screens do not show this capability. The shipping native desktop
Planning screen is outside this backend change.

## Persistence and recovery

Persist round transitions, current grants, review request identity, effect intent and
bounded replay records with the team mutation. Plan text stays in Git. Restart resumes
from recorded state and verifies the live checkout/PR instead of assuming an in-flight
effect succeeded. A recorded, verified merge attests to the exact published Planning
head even when the local clone does not track the remote Planning ref. Cleanup uses the existing linked-worktree safety checks and never forces
removal of dirty, busy, unpublished or unowned worktrees. Treat repository and integration
changes as conflicts while an active round pins them.
A Planning assignment or handover stays in the durable outbox if the task's checkout
cannot be confirmed. A handover saves its delivery binding with the ownership change.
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
