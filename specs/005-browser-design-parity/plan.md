# Implementation Plan: Browser design parity

## Summary

Extend the existing observation and comparison workflow under an explicit
capability. See the [contract](contracts/parity.md) and [acceptance cases](spec.md).
The public deliverable is a portable comparison engine and an agent workflow
for HTML references and running web screens. The worker handles one pair
at a time. The caller owns the state matrix and reference approval.

## Technical Context

The earlier [semantic tree](../004-browser-semantic-tree/spec.md) optimizes
agent reads. It can omit anonymous layout owners. The existing comparator
uses accessibility, node pairs, absolute geometry, selected styles and PNGs.
Its fallback can pair identical labels in order with confidence 0.5.
Browser-to-native comparison has only raster evidence. Preserve these behaviors
for existing callers. A dedicated layout projection avoids enlarging every
agent observation or coupling geometry to interactive refs.

In an exploratory six-row fixture, one 12 px inset and one 4 px gap increase
each produced seven geometry errors in separate runs. Swapping two action IDs
changed zero pixels. Dropping six IDs passed with weak pairs and gave twelve
findings with order pairing disabled. A mobile-only width error yielded seven
geometry and seven clipping findings at 390 px. These are calibration examples,
not hard-coded totals across renderer versions. Separate logic probes showed
that permissions and optional fields change legitimate output. Recreate these
patterns with synthetic data only. Do not import external source or evidence.

## Constitution Check

Planning changes only this feature directory. The owner's merge approves
scope. Use the existing coordinator, per-task review and exact merge evidence.
Follow the [constitution](../../.specify/memory/constitution.md) and
[Pro boundary](../../docs/repository-boundaries.md). Keep browser.v0 in the
standalone Pro helper. No Lite, account, gateway or provider dependencies.
Keep the existing origin fence, rendering limits, isolated profile, cancellation
and content handling. No telemetry, paid calls or additional runtime dependency.

## Project Structure

- A owns synthetic HTML, expected pairs and independent fixture measurements in
  apps/browser/test/fixtures and focused baseline tests. Freeze expected
  outcomes and the shared internal v1 schema in contracts/parity.md before
  writing heuristics. Ship a test validator and independent input pairs for
  both consumers. Changes require updating the fixtures and both consumers.
- B owns private layout collection and lifecycle modules in apps/browser/src.
  In observation.mjs extend the opted-in COLLECT_NODES path inside the
  existing evaluateHandle call. Use an evaluation-local element-to-record
  map for both projections. Return bounded data and only the ordinary summary
  handle prefix. Discard the map before leaving the call. Never zip two
  independently collected lists. In browser-observation.mjs bracket observePage
  and captureLocked with stability checks, binding, cleanup and cancellation.
  Use browser-service.mjs for storage, invalidation and evidence lookup.
  Dispose temporary handles and failed captures on every early exit.
  Expose an internal test seam until E wires the optional public fields.
- C owns pure matching, rule interpretation and disposition functions. Consume
  the same record schema as B via A's hand-authored inputs. Keep side-local
  IDs distinct from keys and action refs.
- D owns geometric analysis and the comparator adapter. Preserve raw evidence
  before caps and keep the default comparison path unchanged.
- E owns protocol validation, service wiring, capabilities, MCP serialization,
  pagination and lifecycle integration. Share evidence accounting with B.
- F owns matrix replay, benchmarks, examples and guidance. Keep the matrix
  runner in tests. No new orchestration service or persistent baseline store.

## Verification and rollout

Run the same local HTML fixtures in the repository browser harness, with
pinned Chromium, scale 1 and reduced motion. Pair the same viewport, theme,
fixture data, font readiness and scripted actions. Cover 800x600 and 390x844,
light and dark, populated and restricted states (eight cells). Add 479 and
480 px checks for a width rule below 480 px. Include an intentional missing
cell, long labels, changed data and a separate clipping defect. For each
required cell list screen, state, revisions, checks, evidence IDs, environment,
coverage and disposition. Compare the requested manifest to the results by
exact key. Reject duplicates and mismatched environments, list skipped cells,
and apply the contract priority over all required cells. No averaging.

Verify all SCs. Repeat the fixed desktop and mobile suites ten times. Report
raw counts, group precision against labeled causes, unexplained residuals,
incorrect confident matches, false passes, encoded response bytes including
all pages, separate MCP text and structured bytes, peak retained evidence and
median/p95 added latency. Compare legacy summary, legacy detail and parity on
identical fixtures. Record the tokenizer if reporting tokens. Never turn bytes
into guessed tokens. Publish only synthetic aggregates and reproducible steps.
Measure the default path with collection disabled and assert zero extra DOM
walks, captures or parity allocations. Keep parity opt-in. If a gate fails,
report it and withhold a recommendation. Roll back by disabling advertisement
and optional entry points together and dropping parity caches. Old clients
keep their existing comparison contract.

Run focused checks per [testing](../../docs/testing.md), public-tree and secret
guards and git diff --check on each PR. Close every created session on failure
as well as success. The leader owns final promotion validation. No UI, native
tree adapter, framework-specific tracing, source edits, Atlas writes, automatic
approval or pixel-perfect cross-platform claims in this round.
