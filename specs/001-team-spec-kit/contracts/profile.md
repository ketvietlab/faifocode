# Proposed Spec Kit V2 profile

## Version negotiation

- Keep planning_workflow values standard and spec_driven. Standard never
  probes specification trees. Add teams.planning_sdd/2 alongside
  teams.planning_pr/1 and teams.planning_sdd/1. When the owner chooses
  Spec-driven and both peers support V2, the client sends
  planning_sdd_version set to 2. An omitted version on Spec-driven
  requests selects V1 for older clients. Reject unknown versions and
  invalid combinations. Never send the new field to a legacy daemon.
- Save the preference only on explicit confirmation. Fix the format for
  the round. Old Spec-driven journal records without a version retain V1.
  Clients limited to V1 must receive a safe response for V2 rounds.
  Reject V1 mutations on V2 rounds. Never reinterpret unsupported V2
  records as V1.
- Extend the existing declare, check, status, get and handoff operations.
  Retain their actor, round number, expected_revision and commit checks.
  Declare an explicit feature_id in V2. Ignore branch names, local
  selectors and other feature directories when choosing the feature.
  Support historical reads. Reject stale requests, unauthorized callers
  and V1 archive operations against V2. Test IPC and agent permissions.

## V2 request and read fixtures

When the daemon advertises `teams.planning_sdd/2`, open a Spec-driven PR
Planning round with `planning_workflow: "spec_driven"` and
`planning_sdd_version: 2`. Until then, opening a V2 round returns
`sdd_version_unavailable`. Existing V2 rounds remain readable. While the
round is open the leader declares and checks the committed head:

```json
{"number":1,"expected_revision":0,"head_commit":"89abcdef0123456789abcdef0123456789abcdef","planning_sdd_version":2,"feature_id":"001-team-spec-kit"}
```

Check uses the same fields with the next revision and omits `feature_id`.
Status takes `number`, `expected_revision` and `planning_sdd_version`.
The local owner calls `team.planning.sdd.get` with `team_id`, `number`
and `planning_sdd_version: 2`, optionally including `expected_revision`.
Omit the revision to fetch the latest state of the named round. Pass a
revision to inspect exactly that check, even after another check or round.
A missing revision returns `stale_revision`. A format mismatch returns
`sdd_version_mismatch`.

This detailed response represents an invalid check with later stages blocked:

```json
{
  "ok": true,
  "sdd": {
    "planning_sdd_version": 2,
    "number": 1,
    "revision": 2,
    "feature_id": "001-team-spec-kit",
    "head": "89abcdef0123456789abcdef0123456789abcdef",
    "state": "invalid",
    "validation": {
      "constitution": {"presence": "present", "valid": true, "blocked": false},
      "agents": {"presence": "missing", "valid": false, "blocked": false},
      "specify": {"presence": "missing", "valid": false, "blocked": false},
      "plan": {"presence": "missing", "valid": false, "blocked": true},
      "checklist": {"presence": "missing", "valid": false, "blocked": true},
      "tasks": {"presence": "missing", "valid": false, "blocked": true},
      "analyze": {"presence": "present", "valid": false, "blocked": true},
      "diagnostics": [
        {"path": "specs/001-team-spec-kit/spec.md", "line": 0, "id": "", "remedy": "Supply the missing artifact."},
        {"path": "specs/001-team-spec-kit/plan.md", "line": 0, "id": "", "remedy": "Supply the missing artifact."},
        {"path": "specs/001-team-spec-kit/checklists/requirements.md", "line": 0, "id": "", "remedy": "Supply the missing artifact."},
        {"path": "specs/001-team-spec-kit/tasks.md", "line": 0, "id": "", "remedy": "Supply the missing artifact."}
      ]
    },
    "convergence": {"state": "pending"}
  }
}
```

`team.get` and `team.list` expose the current round summary under
`plan_sdd`. Fetch details for diagnostics, check history and convergence.
The approval receipt adds `pull_request` and `merge_commit` and changes
`state` to `approved`. Dispatch and delivery state come from the
handoff and convergence records.

Inside the daemon, `team_git::readSpecKitSnapshot` returns the native
feature model and the same Git manifest used to approve the round.
Handoff reads this at the recorded merge commit and compares the resulting
`artifacts` and `baselines` to the receipt before using the model. The
first manifest contains the selected feature paths and the second contains
the project rules. Each value is a Git object ID and mode, with a null
entry recording an absent optional rule file. These manifests stay in
the journal and are excluded from the owner detail response.

## Git inputs

Select exactly specs/<feature_id>/, for example specs/001-team-spec-kit/.
Use three digits, a hyphen and a slug of lowercase ASCII letters, digits
and hyphens. Match the full name. Reserve the feature within the repository
until an unapproved round closes or convergence succeeds. A scope change
while gaps remain uses a new ID and references the earlier revision.
Preserve the earlier gaps without granting completion.

Require .specify/memory/constitution.md at the repository root and spec.md,
plan.md, tasks.md and checklists/requirements.md inside the feature.
Read the root AGENTS.md if present and record absence as well. Pin the
entire feature directory, including supporting files, by path, Git mode
and blob. External references cannot grant authority or replace criteria.
Apply the [V1 reader limits](../../../tasks/team-sdd/artifacts.md) for
bytes, files, depth, encoding, paths, links and diagnostics. Never execute
repository hooks, commands or templates. Checking a snapshot is read-only.

## Markdown subset

Use this [spec](../spec.md), [plan](../plan.md), [checklist](../checklists/requirements.md)
and [task list](../tasks.md) as a positive fixture. Structural headings
and markers follow these examples. Prose may use any supported UTF-8
language. Ignore fenced examples, unrelated comments and prose checkboxes.
Preserve unknown text. Reject ambiguous syntax affecting a required field
with a location and remedy.

1. Constitution and AGENTS.md provide context. The leader records a
   Constitution Check. Agents and the owner assess semantic conflicts.
2. Specify includes numbered user stories (User Story 1 maps to US1),
   priorities, independent tests, AS-nnn scenarios, FR-nnn requirements
   tagged with the parent story and Covers references, and SC-nnn outcomes
   referencing requirements. IDs must be unique by type within a feature.
   Each story needs a scenario, each scenario a requirement in that story
   and each requirement an outcome. Preserve IDs when reordering lines.
   Clarifications record decisions and outstanding questions.
3. Plan includes Summary, Technical Context, Constitution Check and
   project scope. Resolve all required quality checklist items before
   handoff. Reject empty or heading-only inputs and unresolved TODO or
   [NEEDS CLARIFICATION] markers in required content outside examples.
   Treat supporting notes as context, never as executable task input.
4. Group tasks under deliverable headings. The team comment immediately
   below each heading supplies an ID, exact lane and comma-separated
   depends_on IDs or a dash for no prerequisites. Each item has a stable
   Tnnn ID, optional [P], [USn], description and indented Covers and
   Accept lines. Covers lists valid FR-nnn/AS-nnn pairs in the same story.
   Every declared pair needs a step. Every step needs a valid pair and
   criteria. A Verify line on the last item adds one verification step
   for that group. [P] permits parallel work when dependencies and lanes
   allow it. It never overrides ordering or assignment policy. Tnnn is a
   source ID independent of the T-n allocated by Team. A checked item
   cannot establish completion.
5. Analyze checks links in both directions and validates the graph before
   dispatch. Reject missing lanes, duplicate IDs, missing targets, cycles,
   self-dependencies and groups exceeding 12 steps or 20 criteria after
   adding verification. Never truncate. Report path, line, ID and remedy.
   Earlier unmet prerequisites block later stages even when files exist.
   Distinguish presence, validity, approval, handoff and delivery. Plain
   upstream documents may need Team annotations before dispatch.

## Evidence and recovery

- Bind each check to the committed head of the assigned Planning branch.
  Journal the revision and bounded diagnostics. Verify the host repository,
  PR, source branch, target and checked head. Compare the snapshot again
  at the host merge commit before recording approval. Unrelated changes
  outside the snapshot do not alter identity. Never substitute current HEAD.
- Validate the entire mapping before the first write. Enforce handoff
  permissions, including the local owner path when leader_writes_requirements
  is disabled. Key each mapping by repository, round, feature, approved merge
  and deliverable. Commit the task and links together. Reuse the existing
  assignment outbox. Resume missing work after interruptions. Detect source,
  permission, lane or task drift before the next write. Preserve conflicting
  records and notify the owner instead of silently replacing them.
- Brief developers and reviewers with relative paths, approved revision,
  story, criteria, steps and bounded excerpts. Preserve references through
  resets, provider changes and restarts. Keep detailed content out of team.get.
- Recompute Converge on dispatch, acceptance, merge and recovery. Map
  sealed Team acceptance, criteria and task evidence back to every FR/AS
  pair. Require complete mapping, all criteria met, Done and receipts for
  the correct repository, PR, accepted head, target and merge commit.
  A pair covered by multiple steps requires all of them. Reviewers assess
  meaning and test results. An agent assertion cannot serve as proof.
- Return convergence in the detailed round response with state, missing
  source IDs, reasons and verified evidence references. Use pending while
  dispatch or PRs are outstanding, gaps for missing, invalid or conflicting
  evidence, and verified only for complete evidence. Record the result and
  sources atomically. Make replay idempotent. Preserve history per approval.
  Resolve in-scope issues through review on an open PR. Refer post-merge
  gaps to the owner. Do not silently create tasks or rewrite approved files.
