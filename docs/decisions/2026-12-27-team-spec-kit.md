# Feature-based Spec Kit planning in FaifoEngine

Status: proposed for new V2 rounds. [V1](2026-12-26-team-spec-driven-planning.md)
continues to govern its original rounds, including pending archives.

## Context

Teams want to clarify user stories before designing a solution, check
requirements quality separately from implementation and compare actual
delivery with the approved feature. The [Spec Kit workflow](https://github.github.com/spec-kit/quickstart.html)
provides that sequence. Our [pilot](../../specs/001-team-spec-kit/pilot.md)
found that feature identity may differ from the Git branch and that file
prerequisites alone cannot establish consistency or assign a Team lane.

## Decision proposed

Keep the two existing UI choices. Negotiate an explicit, versioned Spec Kit
profile for new Spec-driven rounds. The Pro daemon owns deterministic checks,
immutable approval, mapping and evidence verification. Agents and the owner
resolve ambiguities and assess meaning. Treat repository content as data.
Use the existing coordinator, review gates, worktrees, journal and PR monitor.

Use one explicit feature directory per round and a shared project constitution.
The [profile](../../specs/001-team-spec-kit/contracts/profile.md) defines a
small Markdown subset and the extra associations Team needs. Reuse stable
feature-local IDs and require explicit deliverable boundaries. Do not infer
identity from the current branch, mutable selectors, checkbox numbers or
story titles. Never execute repository hooks to read a specification.

Preserve V2 documents in Git. Derive convergence from verified delivery and
scenario evidence for one approved revision. Report gaps for reconciliation.
Changing scope requires owner approval. The coordinator remains the sole
authority on task completion.

An automatic V2 handoff request is written in the same journal transaction as
verified merge approval. It is bound to the current approval and reuses the
same authorization, source validation, task links and assignment outbox as an
explicit handoff. Restart continues pending requests. An observed failure
exposes retry in Planning, and an owner-only approval stays pending
confirmation. Existing journal entries acquire no new authorization on load.
The assignment outbox checks prerequisites and lane availability before
switching worktrees and again before releasing a developer turn.

Amendments require a completed base handoff so every unchanged group already
has a task to inherit. The owner can retry an earlier approved V2 handoff using
the original approval identity. Binding group eligibility and one-task-per-group
assignment are checked before approval. Follow-up provenance belongs to its
creation repository and moves with the task if it is folded.

A later Spec Kit round can explicitly amend an approved round in the same
repository and integration branch. It declares a new feature ID and pins the
predecessor's approved revision and merge. Review compares the complete
proposed scope to that immutable snapshot. The handoff links unchanged groups
to their original task IDs, creates fresh work for replacements, and excludes
removed groups from the new convergence scope. Existing approval records and
task acceptance retain their original source. Unchanged groups can cite
that evidence through an explicit inherited link. Owner-approved mappings
can adopt an unused board task after verifying its exact task shape.

## Consequences and alternatives

A parallel OpenSpec tree would duplicate authority and require reconciliation.
Replacing V1 in place would reinterpret historical approvals. Requiring the
upstream CLI would add runtime dependencies and mutable per-worktree state.
Instead, retain the V1 reader and closure path alongside the new profile.
Unannotated upstream documents can inform drafting but may need explicit
links before dispatch. Full template substitution, arbitrary plugins,
automatic translation of old plans and a second scheduler are out of scope.

Feature files describe approved intent over time. V2 does not synthesize a
single current capability document by merging deltas. A later round must
explicitly identify any feature it supersedes. Historical evidence remains
bound to the original round.
