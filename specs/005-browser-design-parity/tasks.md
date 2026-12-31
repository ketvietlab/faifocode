# Tasks: Browser design parity

## A. Establish controlled reference cases
<!-- team id=A lane="Developer 1" depends_on=- -->

- [ ] T001 [US1] Reproduce layout, identity and responsive controls with independent expected records.
  Covers: FR-001/AS-001, FR-002/AS-002
  Accept: Supply HTML pairs, explicit parents and identities, expected causes, residuals and matrix keys. Include a clean pair, 1 px translation, inset, gap, reordered IDs, no IDs and mobile overflow.
  Accept: Freeze the shared internal v1 validator and positive and negative records for B and C. Include transparent wrappers, variants, swapped, duplicate and conflicting IDs, optional fields, variable text, permission changes and incomplete coverage.
  Verify: Run focused legacy comparator and fixture tests. Record both repeated-group policies and zero-pixel identity changes with pinned Chromium.

## B. Collect bounded layout and component evidence
<!-- team id=B lane="Developer 2" depends_on=A -->

- [ ] T002 [US1] Collect and link layout, semantic and declared component records.
  Covers: FR-001/AS-001, FR-003/AS-003
  Accept: Recover the six generic row parents. Preserve boxless declared ancestry and distinguish an inert wrapper from a changed variant.
- [ ] T003 [US2] Bind collection to the same scoped capture and enforce the contract limits.
  Covers: FR-006/AS-006
  Accept: Preserve exclusions, stability checks, expiry, cancellation and memory bounds. No extra work on legacy reads.
  Accept: Validate B output against A. Prove identity in the same evaluation during a row reorder or reject instability. Check 150 and 151 semantic nodes, exactly 1000 and 1001 combined records, shorter byte limits, ARIA clipping and no extra retained handles.
  Verify: Run collector and lifecycle tests with moving nodes, oversized scopes, ambiguous roots, excluded data, frame boundaries, Stop and session close.

## C. Match components and classify evidence
<!-- team id=C lane="Developer 3" depends_on=A -->

- [ ] T004 [US2] Implement one-to-one identity matching and order checks.
  Covers: FR-004/AS-004
  Accept: Meet SC-002. Test duplicate IDs, renamed keys, swapped actions, missing components, variant changes and repeated labels.
- [ ] T005 [US2] Resolve explicit caller expectations and preserve unknowns.
  Covers: FR-005/AS-005, FR-006/AS-006
  Accept: Test variable text, conditional extras and permission differences with and without rules. A permitted difference cannot mask unrelated defects.
  Accept: Run C against the frozen A validator and all hand-authored pairs before integration with B.
  Verify: Run pure matching and rule tests against independent expected pairs and disposition tables, including invalid contracts and competing identities.

## D. Explain correlated geometry findings
<!-- team id=D lane="Developer 4" depends_on=B,C -->

- [ ] T006 [US1] Group translations and progressive offsets using measured parent properties.
  Covers: FR-001/AS-001, FR-002/AS-002, FR-003/AS-003
  Accept: Meet SC-001. Preserve raw IDs and distinguish repeated consequences from independent style, clipping and accessibility findings.
  Accept: Keep competing explanations uncertain. Never infer a gap solely from shifted coordinates.
  Verify: Run comparator and grouping tests on inset, gap, shifted parent, mixed axes, unmeasured causes, wrapping, reordered rows and legacy comparison controls.

## E. Expose opt-in parity through Browser MCP
<!-- team id=E lane="Developer 5" depends_on=D -->

- [ ] T007 [US2] Enforce parity scope and capture identity at the public boundary.
  Covers: FR-006/AS-006
  Accept: Test the Observe option allowlist and rejected combinations, zero, multiple and excluded roots, excluded descendant redaction and no published evidence on root failure.
  Accept: Reject a substituted capture even on the same page, revision and action sequence. Verify partial private evidence cannot pass while a clipped public summary can coexist with complete evidence.
  Accept: Exercise both transports with an outside-only pixel change above threshold. Require scoped structured match with contextOnly raster, unscoped review for unexplained pixels, and a genuine in-scope geometry failure in both modes.
- [ ] T008 [US3] Wire observation, comparison, report paging and capability discovery.
  Covers: FR-008/AS-008, FR-009/AS-009
  Accept: Enforce the contract from input validation to MCP output. Preserve plain and native comparisons. Bind exact capture IDs and reject mismatched pairs, stale cursors and state changes.
  Accept: Meet SC-004 with multibyte content, escaped strings, minimum budgets, evidence eviction and both session close orders. Mark page content untrusted and redact synthetic secrets.
  Verify: Run the scope, substitution and raster cases from T007 over JSON-RPC and MCP. Run related protocol, service, MCP, comparator, runtime digest and affected provider integration tests with scripted providers. Document protocol and rollback in the same PR.

## F. Validate the matrix and publish agent guidance
<!-- team id=F lane="Developer 1" depends_on=E -->

- [ ] T009 [US3] Replay required states, compare costs and report limits.
  Covers: FR-007/AS-007, FR-008/AS-008, FR-009/AS-009
  Accept: Meet SC-003 and report SC-001 through SC-004 using plan.md. Distinguish skipped, ambiguous, expected and failed checks. Publish reproducible synthetic aggregates and remaining limitations.
- [ ] T010 [US3] Document how to run and interpret a comparison safely.
  Covers: FR-007/AS-007, FR-009/AS-009
  Accept: Show paired reads, version detection, scoped claims, report continuation, missing-state handling and legacy fallback. Preserve the MCP instruction budget and prevent automatic fixes based on uncertain evidence.
  Verify: Replay the documented examples, matrix and focused skill, MCP and compatibility tests. Check all sessions close and evidence stays local.
