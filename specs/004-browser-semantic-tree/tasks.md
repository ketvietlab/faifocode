# Tasks: Semantic browser observations and measured context costs

## A. Establish the baseline and hierarchy controls
<!-- team id=A lane="Developer 1" depends_on=- -->

- [ ] T001 [US4] Build fixed workflows, an independent reference tree and an offline measurement harness.
  Covers: FR-009/AS-010, FR-012/AS-013
  Accept: Cover all 20 tools, 11 actions, four existing waits and nested observations in Open and Act. Account separately for schemas, arguments, text, structuredContent, images and latency as defined in plan.md.
  Accept: Preserve reproducible synthetic fixtures and aggregate results for the table and 20-step app. Simulate clients consuming text alone or both representations. Associate token counts with a known tokenizer and input.
  Accept: Render the same reference tree with indentation, numbered paths and explicit parent IDs. Supply expected ordered edges, target IDs, page breaks and edit sequences independently of the renderers.
  Verify: Check the harness with known UTF-8 strings, images, deep and wide trees and related MCP tests. Run ten baseline trials per workflow without private data or provider quota.

## B. Read and act on a bounded tree
<!-- team id=B lane="Developer 2" depends_on=A -->

- [ ] T002 [US1] Assign stable IDs, semantic parents and action refs during traversal.
  Covers: FR-001/AS-001
  Accept: Emit id<parentId for each non-root, with optional indentation off by default. Verify identical ordered edges with indentation on, off and stripped. Select the intended row in all 100 seeded reorderings, including duplicate names, groups, dialogs and open shadow roots.
  Accept: Select HTML and ARIA table nodes separately for the new view. Avoid repeating button text in cells or using display labels as exact targets. Compare legacy summary's first 150 nodes and full output with the prior version on the same table.
- [ ] T003 [US1] Render tree, outline, interactive and subtree views.
  Covers: FR-002/AS-002
  Accept: Traverse all 250 rows and over 1250 nodes across bounded pages without gaps or duplicates. Test depth, UTF-8, cursor validation, a 4096-node scope and at most 1000 actionable handles per page. Report incomplete results at 4097 nodes.
  Accept: Preserve IDs across continuations and provide ancestor context within budget. Verify a page starting inside a row reconstructs correctly without indentation. Reject previous refs and cursors invalidated by changes of data, document or scope. Never infer virtual rows.
- [ ] T004 [US1] Share the view across Observe, Open and Act.
  Covers: FR-003/AS-003
  Accept: Advertise capabilities and return the tree once. Preserve earlier requests, ARIA, full output and detailed comparison evidence. Keep page.title and visibleNodeCount in the outer observation for transcript titles. Add the identity ADR and update protocol docs.
- [ ] T005 [US4] Protect page content and bound identity lifetime.
  Covers: FR-011/AS-012
  Accept: Prevent fake node prefixes and refs in page text from creating nodes. Verify redaction, excluded regions and rejection of cross-session use.
  Accept: On pinned Playwright, verify the main-world bootstrap on a page and a popup. Changing WeakMap and its methods after initialization, calling the factory from page code and supplying fake keys cannot affect the worker's IDs. A missing bootstrap fails the view safely. Full loads, Stop and closure release the single retained allocator handle.
  Accept: Force a row reorder between synchronous collection and handle extraction. Check the original DOM object by an independent fixture reference, including two identical Edit buttons. The ref must reach that exact object or be rejected. Repeat with removal and identical-looking replacement. No action may reach the substitute, and temporary handles must be released on failure.
  Verify: Run related protocol, browser-service, MCP, origin, redaction, Stop and comparison tests on local fixtures. Measure nested results too.

## C. Deliver verifiable changes between reads
<!-- team id=C lane="Developer 3" depends_on=B -->

- [ ] T006 [US2] Reconstruct changes and recover from an unusable baseline.
  Covers: FR-004/AS-004, FR-004/AS-005
  Accept: Reconstruct 20 consecutive versions with insertion, deletion, movement, editing and pushState. Retain valid cursors across pushState with identical data. Reset on a main-frame full load or uncertain document identity.
  Accept: Insert before an existing row without renumbering it. Move an intact branch without rewriting descendants. Check parent IDs and sibling order after replay. Reject cycles, dangling parents and ambiguous matches.
  Accept: Verify subtree baseline replacement and baseReady only after complete continuation. Retain one baseline up to 256 KiB. Reset on folded content, missing portions, overflow, missing baseline or uncertainty. Never report those scopes unchanged.
- [ ] T007 [US2] Separate action, wait and observation outcomes and recover current refs.
  Covers: FR-005/AS-006
  Accept: Unchanged cannot revive an old ref. Test a mid-batch error, a failed then condition and a failed observation after a click. Each successful step runs once.
  Accept: Deliver inspect self in C. Recover the correct duplicate Edit button by key and version after delta and unchanged. Repeat the T005 mid-read reorder check for self. Reject forged, foreign, stale and replaced keys. Enforce the handle cap.
  Verify: Compare replay with fresh scoped reads on the dynamic page, including replacement, two pages, two sessions, Stop and navigation. Check cleanup and stale-ref rejection.

## D. Query a scope and check its state
<!-- team id=D lane="Developer 4" depends_on=C -->

- [ ] T008 [US3] Add find, relations and extract to Inspect.
  Covers: FR-006/AS-007
  Accept: Distinguish duplicates, query parents, children and siblings, and extract two columns across pages. Verify versions before returning refs and preserve the snapshot on reads.
  Accept: Derive the current one-based path only on request. Reordering changes the path while preserving identity. Reject obsolete versions and positional paths used as action targets.
  Accept: Own compact inspect for query and fields. Check long attributes, paging and the view's UTF-8 byte budget. Preserve the previous fields behavior without compact mode.
- [ ] T009 [US3] Extend Wait and act.then with immediate checks and bounded waits.
  Covers: FR-007/AS-008
  Accept: Exercise element, state, count and change on a slow form and dialog. Cover pass, fail, unknown, timeout and Stop. Incomplete evidence cannot pass.
  Accept: Use fake instructions and protected markers in browser_wait and act.then with observe omitted and false. Check MCP untrusted-content labels and redaction even when conditions fail.
  Verify: Run related inspect, diagnostics, wait, batch, protocol and MCP tests. Compare with fixture truth and verify caller strings cannot execute.

## E. Bound diagnostic and image results
<!-- team id=E lane="Developer 5" depends_on=B -->

- [ ] T010 [US3] Group logs, summarize network activity and paginate long results.
  Covers: FR-008/AS-009
  Accept: Fit compact output within budget, advance cursors correctly, report dropped records and provide stack details on request. Preserve defaults and the 16 KiB network summary budget.
- [ ] T011 [US3] Allow comparison reports without images.
  Covers: FR-008/AS-009
  Accept: Both comparison tools omit images when image is false. Truncation preserves finding totals. Capture retains saveAs and explicit image delivery.
  Verify: Run related diagnostics, network pagination, capture, comparison and MCP tests with long stacks, images and buffer overflow. Verify legacy behavior.

## F. Compare costs and publish agent guidance
<!-- team id=F lane="Developer 1" depends_on=D,E -->

- [ ] T012 [US4] Replay the same workflows and verify all new boundaries.
  Covers: FR-009/AS-010, FR-011/AS-012, FR-012/AS-013
  Accept: Report before and after results per plan.md, including unavailable token measurements, reset counts, image bytes and p95. Verify synthetic secrets stay out of failures, queries, changes, logs and nested results. Close all created sessions.
  Accept: Compare production parent IDs with all three offline encodings. Report text bytes, measured tokens where available, target errors, reconstruction after pagination and whitespace removal, changed IDs, rewritten lines and delta cost. Separate structural results from any claim about model accuracy.
- [ ] T013 [US4] Select guidance using capabilities and measured evidence.
  Covers: FR-010/AS-011
  Accept: Meet SC-001 through SC-006 and the combined byte gate before recommending the view. Otherwise keep it opt-in and report any gaps. Document role, cell, batch, parent links, paths, scoped reads, fallback and rollback.
  Accept: Shorten existing SERVER_INSTRUCTIONS to keep the complete string below 3072 characters. Preserve mandatory rules and the existing test limit.
  Verify: Replay group A's scenarios. Run related MCP, older-client and affected host integration tests with scripted providers. Check README, skill, reading policy and relevant digest checks.
