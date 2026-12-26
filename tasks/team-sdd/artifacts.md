# Spec-driven v1 artifact contract

This is a proposed fixture for the [plan](plan.md). The task filter illustrates
the workflow in a temporary repository. It adds no filter to the product.
Only the paths in the example repository are relative to that repository.

## Inputs

The leader reads applicable project instructions (including `AGENTS.md`),
current specifications and relevant decisions before proposing a change.
Resolve missing scope and acceptance questions with the owner. Record decisions
and constraints in the proposal and design. Do not copy private instructions,
transcripts or secrets into the change. The daemon treats Markdown as data.

One Planning PR selects one explicit `change-id`. It may span capabilities.
Use `openspec/specs/<capability>/spec.md` for each current spec and
`openspec/changes/<change-id>/` for the four artifact types below. Never infer
the selected change from the last directory modified. A missing baseline is
allowed for a new capability. A Planning delta leaves the baseline untouched.

### proposal.md

```markdown
## Why
Owners need to see which tasks are still open.

## What Changes
Filter board tasks by completion state. Leave sorting and persistence alone.

## Capabilities
- task-filter
```

### design.md

```markdown
## Decisions
Use the existing task state. Preserve input order and keep the selection local.

## Risks
An empty result can look like an empty board. Show a way to clear the filter.
```

### specs/task-filter/spec.md

```markdown
## ADDED Requirements

### Requirement: Filter by completion
<!-- sdd req filter -->
The filter SHALL retain open tasks in their original order.

#### Scenario: Mixed task states
<!-- sdd scenario mixed -->
- **WHEN** Open is applied to open A, done B and open C
- **THEN** the result contains A and C in that order

### Requirement: Clear the filter
<!-- sdd req clear -->
The board SHALL restore the full list when the filter is cleared.

#### Scenario: Clear an empty result
<!-- sdd scenario restore -->
- **WHEN** the owner clears Open on a board containing only done B
- **THEN** the board shows B again
```

### tasks.md

```markdown
## 1. Filter logic
<!-- sdd deliverable logic lane="Developer 1" -->
- [ ] 1.1 Implement the predicate. <!-- sdd item predicate covers=filter/mixed -->
  - Accept: Open returns A and C in input order.
- [ ] 1.2 Test ordering. <!-- sdd item order-test covers=filter/mixed kind=verify -->
  - Accept: The mixed-state fixture passes without mutating the input.

## 2. Board integration
<!-- sdd deliverable board lane="Developer 2" depends_on=logic -->
- [ ] 2.1 Wire the control to the board. <!-- sdd item control covers=clear/restore -->
  - Accept: Clearing Open restores B.
  - Verify: Exercise the clear action with the keyboard on the empty result.
```

## Parsing and validation

- Parse UTF-8 headings, lists and the marked comments outside code fences.
  Ignore formatting examples in fences. Require nonempty named proposal and
  design sections and one delta per declared capability. Require at least one
  normative statement (SHALL or MUST), one scenario per requirement and
  nonempty WHEN and THEN clauses per scenario. Prose may follow team language.
  These structural keywords are fixed for v1.
- IDs are lowercase ASCII letters, digits and internal single hyphens, starting
  with a letter, up to 64 characters. Apply the same restriction to path
  components supplied as IDs. Requirement IDs are unique across capabilities
  in a change, scenario IDs within a requirement, and deliverable and item IDs
  within their respective change-wide sets. Reject duplicate or ambiguous IDs.
  A heading's text, its number and a checkbox position never identify an object.
- Support ADDED, MODIFIED and REMOVED Requirements. Match a baseline requirement
  by stable ID. Add requires absence. Modify requires a unique match and the
  complete replacement requirement with its scenarios. Remove requires a
  unique match, a reason and a testable migration or absence scenario. The
  removal scenario remains in the archived delta. Treat a rename as a title
  change retaining the ID. Block unsupported operations and ambiguous legacy
  targets with a path and remedy. Never guess based on similar titles.
- A deliverable heading declares its ID, exact lane and optional comma-separated
  prerequisite IDs. Map each item to one step with its indented Accept lines.
  `covers` is a comma-separated list of requirement/scenario pairs. Require all
  pairs to exist under the stated parent and every changed scenario to be
  covered. Multiple checks may intentionally cover the same scenario. Reject
  orphans, missing lanes, self-dependencies, unknown dependencies and cycles.
  A final `kind=verify` item supplies the verification step, or group Verify
  lines into one final step, retaining their source item IDs. Require one form
  and count the resulting steps and criteria before dispatch. Use the existing
  Team limits and permission checks. Report overflow without truncation.
- Preserve original bytes outside explicitly edited spans, including unknown
  prose, unrelated comments, fenced examples and line endings. Refuse an edit
  when unknown syntax could affect a target or its meaning. Reject traversal,
  links, non-regular entries, invalid encoding and oversized input with bounded
  path-specific diagnostics. Specify and test size, count and nesting limits
  in the implementation before advertising support. Do not execute file content.

## Expected replay

On a fresh team with the two named lanes, the verified merge yields T-1
(`logic`, steps `predicate` and `order-test`) and T-2 (`board`, step `control`
and its verification). T-2 depends on T-1. Replaying after either insertion
returns the same IDs. Moving an item within a draft preserves its ID. A
different revision after approval requires reconciliation even when it only
renumbers the list.

With T-1 Done and the T-2 PR still open, the three boxes remain unchanged.
After both verified merges and acceptance evidence, a distinct closure task
checks exactly those three boxes, creates the current spec with a Purpose and
Requirements section, and moves the change to
`openspec/changes/archive/<YYYY-MM-DD>-<change-id>/`. Pin the UTC date on first
creation of the closure task so retries reuse the same path. Keep all four
artifacts there, retain the Git history and refuse to overwrite an existing
archive. Only the verified closure merge completes the change.
