# Implementation Plan: Spec Kit for FaifoCode Team

**Feature** 001-team-spec-kit | [Specification](spec.md) | [Decision](../../docs/decisions/2026-12-27-team-spec-kit.md)

## Summary

Use this feature as the pilot, then replay it on V2. The Planning branch
contains documentation only. After the owner merges the Planning PR into
integration, the leader reads [tasks.md](tasks.md) at the merge commit and
creates tasks through existing Team tools. Each implementation PR cites
the Planning PR, source files and IDs. Record differences between expected
and actual behavior in the [pilot log](pilot.md). Replay in an isolated
Git repository and journal to avoid dispatching twice to the real Team.

## Technical Context

- Native C++/Qt Core in the headless Pro daemon. Read a committed Git
  snapshot, validate structure and dependencies and reuse journal transactions.
- Apply the [V2 profile](contracts/profile.md) and existing
  [Planning rules](../../docs/team-planning-engine.md). Reuse coordinator
  authority checks, limits, merge verification, tasks, outbox and criteria.
- The Qt client displays stages, diagnostics, sources and next actions.
  Keep parsing out of the client and core/. Do not execute repository
  scripts or require Spec Kit, Python or Node for native V2 operation.
- Preserve V1 for existing rounds. Advertise V2 only after verifying the
  entire path from round creation through Converge. Disabling advertisement
  must prevent new V2 rounds while retaining access to recorded V2 rounds
  on a capable daemon.

## Constitution Check

Checked the [constitution](../../.specify/memory/constitution.md) before
and after design. Owner approval at the verified commit belongs to B,
test traceability to A, C and E, single Team coordination to B and C,
immutable history to B and E, and quota-free tests to every PR.
No exceptions proposed. A change to a governing principle requires a
separate owner decision before work continues.

## Project Structure

| PR | Lane | Depends on | Deliverable |
| --- | --- | --- | --- |
| A | Developer 1 | None | Reader in apps/daemon/src/teams/sdd, validated model, diagnostics and fixtures |
| B | Developer 2 | A | Snapshot in apps/daemon/src/runtime, coordinator, journal, protocol, approval and read model |
| C | Developer 1 | B | Handoff, permissions, mapping and revision-bound developer and reviewer context |
| D | Developer 3 | B | Existing desktop Planning surfaces using B's responses, including convergence fixtures |
| E | Developer 2 | C and D | Evidence reconciliation, integration, compatibility, documentation and capability rollout |

C and D can run concurrently after B merges. B fixes the read contract
before D starts. D neither parses artifacts nor writes the journal. E
verifies both paths on the same integration base. Each task has a separate
worktree and independent review because it affects authority, provenance
or the owner's interpretation of progress. The leader merges only the
accepted head into integration.

## Quality gates

1. **Specify and Clarify.** Read the project rules and existing specifications.
   Identify stories, acceptance scenarios and measurable outcomes. Ask the
   owner about unresolved scope and record the answers in the specification.
2. **Plan and Checklist.** Record the design, risks and [requirements quality
   review](checklists/requirements.md). Add research, data models, contracts
   or quickstarts only when useful. See [observations](pilot.md) and
   [acceptance walkthrough](quickstart.md).
3. **Tasks and Analyze.** Check dependencies, bidirectional links, duplicate
   IDs, authority and limits. The leader assesses meaning, conflicts and
   feasibility before opening the PR. The owner decides scope during review.
   Recheck changed drafts. Block dispatch on outstanding errors.
4. **Implement.** Start after verified merge. Each PR includes tests,
   related contract documentation, build evidence, review and its own
   merge. Route findings to the task owner. Avoid concurrent tasks.md edits.
5. **Converge.** Compare evidence for every AS and SC, noting test coverage,
   gaps, owner interventions and differences from manual execution. For
   this Standard pilot the leader records final results including E in the
   Team report after its merge. A separate fixture exercises native V2.

## Verification

Apply [docs/testing.md](../../docs/testing.md) to each PR's final head.
Run affected tests while editing and the full Pro build and unfiltered
default CTest suite for shared changes. Use the dev preset, Qt offscreen
and fake providers. Record passes, skips, environment failures and reruns
separately. Focused tests cannot replace the required matrix. Format C++,
run git diff --check and observe file size and public tree rules in AGENTS.md.
Any core/ impact requires revisiting scope and running Lite as well.
This plan covers no release, installation or promotion beyond integration.
