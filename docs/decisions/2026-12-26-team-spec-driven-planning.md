# Spec-driven Planning in FaifoEngine

Proposed for the first version. See the [delivery plan](../../tasks/team-sdd/plan.md)
and [artifact examples](../../tasks/team-sdd/artifacts.md).

## Context

[Planning by pull request](2026-12-14-team-planning-by-pull-request.md) already
identifies a repository, an owner-controlled round, a branch, a PR head and a
merge commit. A team needs a repeatable way to turn approved requirements into
[deliverables and steps](2026-12-09-team-task-steps.md) and keep the resulting
specifications useful after delivery. A document can describe intent, but it
cannot prove that a particular change shipped.

## Decision

Offer an optional Spec-driven workflow within PR Planning. Keep Standard as
the default. The owner picks the workflow for a round. Only an explicit choice
changes the team's preference. The leader uses the existing plan checkout and
clarifies scope with the owner. Agents write prose and judge its meaning.
Native C++/Qt code in the Pro daemon checks the document structure, dependencies
and references. It supplies a deterministic mapping to existing Team operations.
The desktop displays the daemon's findings. Keep the headless path usable without
the desktop or another language runtime.

Use a bounded Markdown subset with stable IDs in comments. Store the proposal,
design, specification deltas and checklist in Git. Preserve unrecognised text
byte for byte or refuse an unsafe edit. Read the approved snapshot at the
verified merge commit, including the baseline specification blobs. The journal
keeps revision-specific links to tasks and evidence. A replay resumes the same
mapping. Switching workflow or provider cannot reinterpret earlier work.

Keep task permissions, dispatch, review, exact-head acceptance and
[completion by verified merge](0118-team-tasks-done-by-pull-request.md)
in the Team coordinator. A final task owns the only worktree that updates the
checklist, applies the deltas and archives the change. It has its own review
and merge. Until then, the archive is at most a proposal on that branch.

The local owner requests that task with `team.planning.sdd.archive.create`,
using the team, round number, expected revision and approved merge commit.
Assign/start it through ordinary Team operations. With the archive checkout
idle and based on the current integration commit, use
`team.planning.sdd.archive.prepare` with the team and archive task ID. The
daemon journals the target and base before the first file write. On an
interrupted write, repeat preparation on that base. The daemon only resumes
paths that still contain their original or exact desired bytes. Preserve
unexpected files and reconcile them before retrying.

The writer supports the artifact contract's stable-ID delta subset. A
replacement or removal with unrecognised material in the target requirement
blocks preparation. Additions and unrelated baseline regions retain their
existing bytes. The source artifacts are moved into the UTC-dated archive;
only evidenced checkbox bytes change. Review and merge the exact generated
change using the normal Team PR policy. If integration advances, synchronize
the archive branch and repeat preparation and review on the new base. Merge
verification requires the recorded base as first parent and the exact archive
tree changes. Archive PRs with extra changes or an unverified merge stay
unarchived. Journal replay keeps the task and the approved Planning identities
separate from the completed archive PR identity.

## Consequences

- A team can adopt this incrementally. A repository containing OpenSpec files
  has no effect on Standard. Unsupported clients can keep using Standard.
- References make reordering safe and allow a bounded task context. Authors
  must supply IDs and explicit coverage. Broken references, unavailable Git
  objects and changed baselines can block progress and require reconciliation.
- An external CLI would impose another installation and potentially different
  parser versions across machines. A second scheduler would duplicate review,
  worktree and recovery policy. Both are excluded. So are arbitrary workflows,
  full OpenSpec round-tripping and a separate Spec Kit mode.
- Roll out the capability only once validation, recovery, delivery and closure
  work together. Keep journal links readable if new rounds are disabled.
