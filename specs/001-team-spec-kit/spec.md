# Feature Specification: Spec Kit for FaifoCode Team

**Feature** 001-team-spec-kit | **Status** Draft | **Date** 2026-12-27

The owner wants to use GitHub Spec Kit to develop SDD V2 and learn where
its workflow creates friction in a real Team. Once V2 ships, a new Team
should be able to follow the same process with FaifoCode alone.

## Clarifications

- Retain Standard and Spec-driven, native execution, one feature per
  round, owner approval by Planning PR and compatibility with V1.
  The pilot uses upstream tools only to exercise the method.
- Proposed for owner approval in this PR: new V2 rounds retain feature
  documents in Git. Converge checks delivery evidence without a separate
  archive PR. V1 rounds keep their archive process. Show outstanding work
  to the owner and require a new round for scope changes. See the
  [proposed decision](../../docs/decisions/2026-12-27-team-spec-kit.md).
- This pilot uses Standard to author the documents before V2 exists.
  The leader performs the steps manually, records [observations](pilot.md)
  and later compares them with an isolated V2 replay. The pilot cannot
  approve its own plan.

## User Scenarios & Testing

### User Story 1 - Agree on a feature (Priority: P1)

As an owner, I need to see the intended outcome, ambiguities and acceptance
conditions before splitting work. This comes first because a scope error
affects every task. Test independently with a repository containing both
layouts and a legacy client.

- AS-001 Choosing Standard leaves both specification trees unread and untouched by SDD. Reopening an earlier round preserves its format.
- AS-002 Missing artifacts, unanswered questions, contradictory references and unresolved policy conflicts identify the issue and next action. No handoff is possible.
- AS-003 Inspecting an older revision after a new check shows the correct results for each round. Cancelling the workflow picker keeps the saved choice.

### User Story 2 - Deliver the approved revision (Priority: P1)

As a leader, I need predictable assignments. Developers and reviewers
need the same approved context across provider changes. Test independently
with a two-deliverable task filter and restart after the first assignment.

- AS-004 An open, closed-unmerged, wrong-head, cancelled or manually ended plan creates zero tasks from the draft.
- AS-005 After a verified merge and handoff, filter logic and its test share one task. Board integration depends on that task. Replaying or changing provider preserves links and criteria.
- AS-006 When the leader cannot write requirements, only the owner can dispatch. A changed lane, source or mapping stops the next write with a conflict.

### User Story 3 - Prove delivery (Priority: P1)

As an owner or reviewer, I need to identify missing evidence even when
every checkbox is ticked. Test independently by removing one result from
a complete fixture and comparing both outcomes.

- AS-007 An open PR, incorrect head or missing scenario result identifies the gap. The system creates no extra task and leaves the approved plan and Team Done state unchanged.
- AS-008 With all evidence verified, the owner can inspect convergence and its sources after restart. V2 requires no archive PR.
- AS-009 New scope goes back to the owner. A follow-up round retains the previous history. An in-flight V1 archive can still finish under its original rules.

### Edge Cases

Handle equal numeric feature prefixes, a changed local feature selector,
duplicate IDs, wrong story references, a branch name different from the
feature, missing Git objects, symlinks, concurrent requests, interrupted
journal writes, edited approvals, over-limit criteria and unauthorized
actors deterministically. Preserve work already recorded correctly.

## Requirements

### Functional Requirements

- FR-001 [US1] Preserve the Standard default, explicit preferences, the round format and legacy data. Covers AS-001.
- FR-002 [US1] Distinguish missing, invalid, blocked, valid and approved inputs from project rules through Analyze. Trace each requirement through its scenarios to verification. Covers AS-002.
- FR-003 [US1] Show the owner the current stage, diagnostics and remedies for a specific round and revision, including history. Covers AS-003.
- FR-004 [US2] Dispatch only from the verified merge. Preserve manual ending and cancellation semantics. Covers AS-004.
- FR-005 [US2] Group steps by deliverable, retain dependencies and context, and avoid duplicates on retry. Covers AS-005.
- FR-006 [US2] Enforce owner authority and Team limits. Refuse conflicting writes. Covers AS-006.
- FR-007 [US3] Report evidence gaps per scenario and verify both commit provenance and mapping before concluding. Covers AS-007.
- FR-008 [US3] Persist an auditable convergence result without editing the approved plan. Covers AS-008.
- FR-009 [US3] Return scope changes for approval and retain V1 closure semantics. Covers AS-009.

## Success Criteria

- SC-001 Three fixtures with an unresolved question, missing ID and dangling reference each report the error location and produce zero assignments. FR-002, FR-003, FR-004.
- SC-002 One restart and ten retries produce exactly two implementation tasks, one dependency and three implementation steps plus their verification steps. FR-005, FR-006.
- SC-003 Removing any required evidence or changing a head prevents convergence. The complete fixture covers 100% of scenarios with zero extra tasks and zero file writes. FR-007, FR-008.
- SC-004 Standard, old clients, an active V1 implementation and an in-flight V1 archive pass regression tests. The V2 demo runs without a Spec Kit CLI or provider quota. FR-001, FR-009.

See the [plan](plan.md), [requirements checklist](checklists/requirements.md)
and [tasks](tasks.md).
