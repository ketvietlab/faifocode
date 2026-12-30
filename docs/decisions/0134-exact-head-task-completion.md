# ADR 0134: Acceptance is consumed by Ready and verified completion

Status: proposed (implementation validated; independent review pending)
Amended by [2026-12-08](2026-12-08-pr-report-keeps-acceptance.md): the pull request link is
not part of the acceptance, and an unverified merge asks the user.
Amended 2026-12-23: the acceptance has its own digest (version 2), and a git that does not answer
withdraws nothing. See "What an acceptance covers" and "Git that does not answer".
Date: 2026-11-17

## Context

The route decision introduced in ADR 0129 was an audit record without a Ready
consumer. Separately, ADR 0118 allowed a merged PR or a leader-provided URL or
hexadecimal string to finish a task without enforcing its review requirement.
Neither a route label nor a string supplied by an agent proves a merge.

## Decision

A successful host-verified `developer_leader` decision moves the exact assessed
head to Ready. `developer_reviewer` follows the existing independent review queue;
unsupported verification goes directly to that queue rather than requiring an
unproductive leader pass. Advice remains independent of tasks and worktrees.
Confidence supplements the mandatory daemon checks and grants no user permission.

The daemon persists a `completion_acceptance` (version 2; version 1 until 2026-12-23) with
the accepted head, context digest, source, actor, timestamp and an opaque origin identifier.
Only validated daemon paths write one, all through `completion::seal()`, which checks who may
accept from each source and records nothing otherwise:

| Source | Actor when it is recorded |
|---|---|
| `independent_review` | A reviewer of the team, not the task's owner |
| `leader_review`, `leader_policy`, `leader_acceptance`, `leader_targeted_verification` | The team's leader, not the task's owner |
| `developer_verified_fix` | The task's owner, a developer, while the team allows it (ADR 0114) |
| `owner_acceptance` | The user |

The original short-lived receipt is consumed before the state transition; no
receipt revision is rewritten or reused to authorize a later completion.

The durable context binds the task, delta, owner, requirements, findings, route,
dependencies and execution repository, as listed under "What an acceptance covers".
Merge decisions do not change the assessed delta or replace the
separate user merge permission. A change of what is covered invalidates Ready,
withdraws its merge offer and leaves an actionable blocked task. Its owner can
resume work and obtain fresh proof or review. Resuming Ready also revokes the
previous acceptance deliberately. Independent review can establish Ready while
dependency completion is pending; those dependencies must be Done before merging
or completion. Criterion text remains bound, but submitter checkbox bookkeeping
is not substituted for the reviewer verdict. Leader policy acceptance continues
to require every criterion and dependency before Ready.

Automatic completion requires current acceptance and independent host facts:

- Git-only completion must contain the same accepted branch head, with a known
  pinned origin and a currently readable, clean checkout. Recheck those live
  facts when applying the asynchronous merge answer. A later head is never
  finished merely because an older probe said it was already merged.
- PR completion must match the accepted head, branch, repository identity and
  configured integration target. The host reads PR facts, the clean current
  checkout and the repository origin. Squash/rebase merge commits remain distinct
  from the accepted source head. Missing, stale or mismatched facts finish nothing.
- The origin is read from Git at acceptance and checked again at completion.
  Store only its canonical digest, never a URL containing credentials. A fork
  with the same commit and branch is not the accepted execution repository.
- `team_task_close` requests this verification for Ready work; its argument is
  a reference to check, not proof. Offline or unknown results leave work unfinished.
  Neither a tool call nor a generic state assertion marks Ready or Done.

Only a trusted local user command can deliberately override completion:
`team.task.move` with `state: done`, boolean `user_override: true` and a nonempty
note. It records `user_completion_override`, explicitly without claiming a
verified merge or reviewer verdict. Agent tools do not expose this command.
Since 2026-12-29 the user can also give it for one task by answering a decision: when the
answer is the choice the leader marked `close_choice`, the task's owner or the leader closes it
with `team_task_close` and the decision id. The authority is the stored answer of the user, not
the tool call, and the history records `authority: user_decision` with the decision id.
The existing paired command allowlist is unchanged; no new paired override UI
is implied. Ordinary user merge decisions and merge policy remain separate.

## What an acceptance covers

Until 2026-12-23 the acceptance used the digest of a routing receipt, which is
short-lived and covers the whole team (ADR 0133). Adding a member, changing a
provider or renaming the team then withdrew finished reviews. An acceptance now
has its own digest: an explicit list of fields, so a field added later is not
covered by accident. `TeamAcceptanceRecordTest` sorts every stored key of a task
and of a team into covered or not, and fails on one that is not sorted. Routing
receipts keep their digest and stay as strict as before.

| Field | Covered | Why |
|---|---|---|
| Team id, task id | Yes | A result does not move to another task |
| Head, branch, base commit | Yes | The code that was reviewed |
| Owner | Yes | Another owner's work was not reviewed |
| Repository and integration branch the task works in | Yes | Where the code goes |
| The task's own copy of these two | No | Covered above; the daemon writes the copy when the team moves to another repository and the task stays |
| Title, description, criterion text, order and step, steps, dependency list | Yes | The requirements |
| Criterion checkboxes, current step | No | The submitter's bookkeeping. A source without a review round still needs every criterion met |
| Each dependency's head, branch, repository, integration branch, title, description, criterion text, steps and dependency list | Yes | The review assumed that work |
| Everything else of a dependency | No | Completion requires Done on the board or in the archive journal. A dependency already archived when accepted is bound by its task ID. |
| Review findings, routing decision | Yes | The grounds of the result |
| Source, actor, time, head and origin of the record itself | Yes | A stored record that was altered does not hold |
| State, review block | No | Checked directly |
| Pull request | No | [2026-12-08](2026-12-08-pr-report-keeps-acceptance.md) |
| Lane, worktree | No | A label and a path. Completion reads the checkout itself |
| Question, resume state, held assignment, review rounds, limits and place, reviewer, branch naming, planning ids, history, revisions, merge offer | No | Coordination, or bookkeeping of a finished round |
| Members and their settings, team settings, shared agent rules and their revision, merge policy, plan, pause, turn budget, how long updates are held for the leader | No | How the team runs, not what was reviewed |
| Decisions | No | An answer that changes the work does so through the fields above |
| Spec-driven workflow preference, round record and round history, Standard Planning tracking, task associations and round history | No | These records capture Planning provenance. A running task retains its own requirements and acceptance. |
| Planning repository switch checkout and source | No | These locate the draft. Task acceptance binds the task's own repository scope. |
| Plan reviews (`plan_reviews`) | No | What a reviewer said about a plan before its merge. No task is accepted by it. |
| Spec Kit follow-up source and folded source records | No | These trace why work was created. The task requirements, steps and execution scope remain bound. |

| Event on a Ready task | Acceptance |
|---|---|
| A member is added; another developer leaves | Kept |
| The owner edits or clears shared agent rules (ADR 0114 § Shared rules) | Kept. The task's repository, integration branch and criteria still bind its acceptance |
| The reviewer or leader who accepted leaves or changes provider | Kept. The role was checked when it was recorded. The leader voids a verdict that is no longer trusted |
| The task's owner leaves, or hands it over | Lost, and with it the merge offer, an open merge decision and a permission to merge; the task goes back to To do or to its new owner |
| Lane, provider, model, effort, permission of any member, requested or applied | Kept |
| Team name, goal, language, limits, review place, planning, context threshold | Kept |
| Paused, resumed, stopped at the turn budget | Kept; work merged meanwhile is still finished |
| `developer_fixes_minor` is turned off | `developer_verified_fix` is lost, and turning it on again does not restore it; other sources are kept |
| `merge_policy` changes | Kept. Merge offers, open merge decisions and permissions are withdrawn, and the task is offered again under the new setting (ADR 0114 §5) |
| A question is asked, answered or withdrawn; a note, a pull request | Kept |
| A checkbox is cleared | Kept after a review round; lost for the other sources |
| Title, description, criteria, steps or dependency list change | Lost |
| A dependency's head, branch or requirements change | Lost |
| A dependency is reviewed, becomes Ready or Done on the same head | Kept. Once the last one is Done, also by the user's hand, the task is offered for merging |
| The head moves, or the branch gets another commit | Lost |
| The team changes its integration branch | Lost |
| The team moves to another repository and the started task stays in the old one | Kept |
| The origin changes | Lost |
| A blocking finding, the leader voids the verdict, or work on the task goes on | Lost, and with it the merge offer, an open merge decision and a permission to merge. The next Ready is offered again |
| The daemon restarts | As before the restart |

## Git that does not answer

Completion reads the origin, the branch head and the checkout again. A read that
fails (git times out, is stopped, or the disk is away) is not an answer: the task
stays Ready, is not finished, nothing is written, and the next check asks again.
Only an answer that differs withdraws the acceptance: another origin or none, a
moved head, changes that are not committed, and also a branch or a checkout that
was removed, because no later check could read those. Whether the branch is there
is asked on its own: a head that could not be read is not a deleted branch, also
when the integration branch already has the commit. `team_task_close` still
refuses when it cannot read. An acceptance recorded while the origin could not be
read has no origin to finish against, and is withdrawn at the next check that
reads one.

## Compatibility and verification

A version-1 record on a Ready task is judged once, when the daemon loads the team
and by all the rules it was written under, including the old digest. One that
holds becomes a version-2 record of the same head, source, actor and time; any
other blocks the task. A field that is missing or of another kind is not read as an
empty one, the origin included. After loading, version 1 never holds. A daemon before
2026-12-23 accepts only version 1, so going back to one blocks Ready tasks and
asks for another review.

Old documents omit acceptance and still deserialize. A legacy Ready task is not
silently grandfathered into proof: its owner can resume and submit current work
for review, or the user can make the distinct intentional override. Unknown
acceptance versions and malformed or rebound records confer no exception.
This supersedes the unconditional completion rules in ADR 0118, not its bounded
remote probe, fairness, merge-commit audit or dependency accounting.

Regressions must cover the actual producer/host/tool consumer reaching Ready,
mandatory-review bypasses, changed heads and policies, independent review and
finding closure, replay/serialization, wrong-repository PR facts, origin changes,
offline/unknown results and explicit user authority. These changes must receive
independent review; their own policy cannot approve their implementation.
