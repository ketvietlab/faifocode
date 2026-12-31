# Feature Specification: Semantic trees for FaifoCode Browser

Round 2 builds on [ADR 0017](../../docs/decisions/0017-lean-agent-reads.md)
and [watching the agent's browser](../002-agent-browser-tab-watch/spec.md).

## Clarifications

The owner chose explicit node and parent IDs for the new view. Indentation is
optional. An agent can request a numbered path to locate a node in one version
of the tree. A change of position must never redirect an action.

This proposal covers agent reads and interactions across the browser toolset.
It leaves the live preview and Chrome window controls unchanged. The owner's
merge approves the scope and measurement targets. The targets below are
proposed acceptance criteria. No token measurements have been made yet.

## User Scenarios & Testing

### User Story 1 - Choose the right control in context (Priority: P1)

As a user, I want the agent to distinguish controls with identical names.
Test independently on a local page with two rows, two Edit buttons and a dialog.

- AS-001 The agent identifies each button's row and table from the parent IDs even after all indentation is stripped. Each actionable line carries its state and ref. Selecting Edit in row B opens only B's dialog.
- AS-002 When a depth or size limit hides part of the tree, the agent can expand a branch or read the next page without requesting all preceding rows. Parent links survive page boundaries.
- AS-003 The same view works in Observe and in observations attached to Open or Act. Older clients can still read summary and full results and compare captures.

### User Story 2 - Read just what changed (Priority: P1)

As a user, I want the agent to track the outcome of an action without losing
context. Test independently on a page that adds, removes, moves and replaces rows.

- AS-004 After an edit, the agent sees B's changes and the success message. Across 20 consecutive updates including pushState, each reconstructed tree matches a fresh read of the same scope. Inserting a row before B changes B's position without renumbering B or its descendants.
- AS-005 On navigation to another document, replacement with an identical-looking control, a lost baseline or changed filters, the agent gets a fresh tree when a merge is uncertain. An expired ref never performs an action.
- AS-006 An unchanged complete scope produces a short reply. The agent can recover the current ref for a duplicate name by key. A stopped batch reports which steps ran so the agent never repeats a successful action to recover a missing read.

### User Story 3 - Ask a specific question (Priority: P2)

As a user, I want to find a row, extract selected columns and verify the result.
Test independently with a paginated table and a slow-loading form.

- AS-007 A scoped search by role and name distinguishes duplicate results. The agent can inspect relatives, ask for the current numbered path and extract two columns across pages.
- AS-008 The agent can wait for Save to become enabled and check a row count and button state. A mismatch returns concise evidence. Incomplete evidence cannot pass.
- AS-009 On a noisy page the agent sees grouped errors and can request bounded details without skipping records. Saving a capture or requesting a comparison report with images disabled sends no image.

### User Story 4 - Measure the whole workflow and preserve compatibility (Priority: P1)

As a user, I want evidence of both cost and correctness. Test independently by
replaying fixed MCP workflows through scripted clients without calling a provider.

- AS-010 For all 20 tools, the report separates schemas, arguments, result representations and images. It reports token counts only for identified tokenizers and inputs.
- AS-011 Reading, editing and checking lead to the same business outcome before and after the change. Agents fall back to the old protocol on older workers.
- AS-012 Synthetic secrets, page text resembling instructions, Stop, page closure and two simultaneous sessions exercise existing trust and lifecycle boundaries.
- AS-013 On the same trees and edits, compare indentation, numbered paths and explicit parent IDs. Measure target selection, reconstruction after pagination and the cost of inserting or moving a branch.

## Requirements

### Functional Requirements

- FR-001 [US1] Expose roles, names, states, stable node IDs, explicit parent IDs and snapshot-scoped action refs in a single semantic view. Covers AS-001.
- FR-002 [US1] Support outlines, interactive views, subtrees and bounded continuation with version checks. Covers AS-002.
- FR-003 [US1] Share the view format across Observe, Open and Act while preserving legacy reads and detailed evidence. Covers AS-003.
- FR-004 [US2] Compare on demand, validate the baseline, preserve identity across moves and recover safely when a tree cannot be reconstructed. Covers AS-004, AS-005.
- FR-005 [US2] Report unchanged scopes and step outcomes, resolve verified keys to fresh refs and separate read failures from action failures. Covers AS-006.
- FR-006 [US3] Provide bounded declarative search, relationship and current path queries, and extraction. Covers AS-007.
- FR-007 [US3] Provide timed waits and immediate typed checks with concise evidence. Covers AS-008.
- FR-008 [US3] Bound diagnostic replies, support continuation and allow comparison images to be omitted. Covers AS-009.
- FR-009 [US4] Measure transport and observable costs on fixed fixtures and publish methods and limitations. Covers AS-010.
- FR-010 [US4] Compare outcomes and costs before recommending the new view to capable agents. Covers AS-011.
- FR-011 [US4] Preserve origin policy, untrusted-content labels, redaction, session boundaries, Stop and resource limits across all new reads. Covers AS-012.
- FR-012 [US4] Benchmark three hierarchy encodings against the same independent reference tree and target sequence. Covers AS-013.

## Success Criteria

- SC-001 Select the intended row in 100 of 100 seeded reorderings with or without indentation. Each page fits its budget. Traversing static data yields every result once. Legacy client checks pass. FR-001, FR-002, FR-003.
- SC-002 All 20 small updates to a complete scope reconstruct correctly without a reset caused by pushState. No folded tree is reported unchanged. No stale, repeated or misdirected action occurs. FR-004, FR-005.
- SC-003 Queries and checks match the fixture, including the current path after reordering. Read all retained logs and requests, report dropped records and send no image when disabled. FR-006, FR-007, FR-008.
- SC-004 Report on all 20 tools, 11 actions and four existing wait conditions. Reduce median total response text bytes by at least 50% versus summary for each of the table and dynamic-page workflows with equal outcomes. FR-009, FR-010.
- SC-005 No protected marker leaks, no cross-session read succeeds and no handle survives closure. FR-011.
- SC-006 Report all three encodings on every hierarchy fixture. The explicit parent format recovers every edge and sibling position after pagination and whitespace removal. Inserting before an intact branch causes zero ID changes in that branch. FR-012.

See the [plan](plan.md), [contract](contracts/observe.md), [tasks](tasks.md)
and [requirements checklist](checklists/requirements.md).
