# Tasks: Spec Kit for FaifoCode Team

Each group maps to one Team task and one PR. See the [delivery plan](plan.md)
and [profile](contracts/profile.md). Keep IDs stable when reordering.
The checklist describes approved scope. Team records actual progress.

## A. Reader and Analyze
<!-- team id=A lane="Developer 1" depends_on=- -->

- [ ] T001 [US1] Read the feature snapshot and project rules in the Pro daemon.
  Covers: FR-002/AS-002
  Accept: Parse this feature. Reject symlinks, aliases, oversized inputs and unsafe paths. Never execute repository content.
- [ ] T002 [US1] Validate artifact order, stories, requirements, scenarios, checklist and tasks.
  Covers: FR-002/AS-002
  Accept: Locate unresolved markers, wrong parents, duplicate IDs, orphans, cycles and oversized groups. Ignore fenced examples.
- [ ] T003 [US1] Expose a deterministic source model and coverage to the coordinator.
  Covers: FR-002/AS-002
  Accept: Reordering before approval preserves IDs. Resolve ties deterministically. Include positive and negative fixtures.
  Verify: Run SDD artifacts, task steps, lanes, Planning PR tests and the applicable Pro matrix.

## B. Planning rounds and approval
<!-- team id=B lane="Developer 2" depends_on=A -->

- [ ] T004 [US1] Bind workflow, version and feature to a round and support legacy clients.
  Covers: FR-001/AS-001
  Accept: Standard performs no SDD file access. Directories never select the workflow. Old V1 rounds survive restart. V2 remains unadvertised.
- [ ] T005 [US1] Extend declare, check, status and revision-specific journal reads.
  Covers: FR-002/AS-002, FR-003/AS-003
  Accept: Supply D with sample responses including diagnostics, stage status and convergence. Reject stale writes. Keep details out of list responses.
- [ ] T006 [US2] Pin the reviewed inputs and compare Git objects and the Planning PR receipt before approval.
  Covers: FR-004/AS-004
  Accept: Reject wrong heads, missing objects, altered inputs, unmerged closure and failed journal writes. Preserve authority and history on cancellation, manual ending and retry.
  Verify: Run protocol, Planning PR and acceptance record tests with real Git and journal, a fake host and the Pro matrix.

## C. Dispatch and context recovery
<!-- team id=C lane="Developer 1" depends_on=B -->

- [ ] T007 [P] [US2] Map each deliverable to a task with its lane, dependencies, steps and criteria.
  Covers: FR-005/AS-005, FR-006/AS-006
  Accept: The filter fixture yields two tasks and one dependency. Validate limits and permissions before writing. Require owner dispatch when leader requirements are disabled.
- [ ] T008 [US2] Persist links and reuse the outbox. Stop safely on drift.
  Covers: FR-005/AS-005, FR-006/AS-006
  Accept: Interrupted writes, restart, concurrent requests and ten retries never duplicate work. Preserve conflicting mappings.
- [ ] T009 [US2] Restore sources and criteria in developer and reviewer briefings.
  Covers: FR-005/AS-005
  Accept: Retain merge commit, IDs, paths and bounded context after reset or provider change. Repository text grants no authority.
  Verify: Run Planning PR, protocol, flow, agent tools, context reset, provider switch, review and the Pro matrix.

## D. Desktop Planning progress
<!-- team id=D lane="Developer 3" depends_on=B -->

- [ ] T010 [P] [US1] Negotiate the version through the two existing choices in New Team and New planning.
  Covers: FR-001/AS-001, FR-003/AS-003
  Accept: Defaults, saved preferences, Cancel and legacy peers retain their behavior. No third workflow appears.
- [ ] T011 [US1] Show steps, locations, remedies and round-specific results from B's responses.
  Covers: FR-002/AS-002, FR-003/AS-003
  Accept: Ignore late stale responses. Distinguish validation, approval, dispatch, convergence and V1 archive. Never claim success without evidence.
  Verify: Run New Team, Team page and protocol tests, Qt captures at both widths in all themes and zoom levels, and the Pro matrix. Apply AGENTS.md issue 402 rules.

## E. Converge and end-to-end acceptance
<!-- team id=E lane="Developer 2" depends_on=C,D -->

- [ ] T012 [US3] Reconcile evidence for every step and requirement/scenario pair.
  Covers: FR-007/AS-007, FR-008/AS-008
  Accept: An open PR, wrong head, unmet criterion or wrong receipt prevents verified status. Persist complete results atomically and restore them after restart.
- [ ] T013 [US3] Return gaps to the owner and preserve history and V1 closure.
  Covers: FR-007/AS-007, FR-009/AS-009
  Accept: No implicit scope changes, extra tasks or Git writes. An in-flight V1 archive resumes safely. V2 rejects V1 archive commands.
- [ ] T014 [US3] Replay the pilot and demo on V2, document the results and enable the capability.
  Covers: FR-008/AS-008, FR-009/AS-009
  Accept: Compare grouping with the manual round. Record differences, limitations and interventions observed before E merges in its PR. No CLI dependency. Report E's own final result after merge.
  Verify: Run the quickstart with real Git and journal, fake host and providers, V1 regression and desktop integration tests, then full Pro build and unfiltered CTest on the final head.
