# Implementation Plan: Semantic browser trees and measured context costs

## Summary

Measure the existing workflow, introduce a bounded tree with explicit parent
IDs, then use that tree for queries and incremental reads. Compare the entire
workflow before recommending the new view to agents. The [specification](spec.md)
defines the outcomes and the [contract](contracts/observe.md) defines the wire
format. Each group in [tasks.md](tasks.md) delivers one PR into `integration`.

## Technical Context

At `461e24b78`, browser.v0 uses Node 22+, Playwright Chromium, JSON-RPC and MCP.
Observe collects flat nodes and a separate ARIA string. Summary defaults to
150 nodes and 6000 ARIA characters and stops adding nodes near 32000 bytes.
Open and Act can omit ARIA after budgeting. Full retains styles. MCP emits
text and structuredContent. Measure both representations separately because
client behavior determines what reaches a model.

Share traversal and filtering rules. Keep the new table selector separate from
legacy summary and full. Keep tree rendering, pagination and comparison outside
`browser-service.mjs`. Group B registers a main-world init script before
creating pages. It captures the original WeakMap operations and provides a
factory for independent allocators. The worker retains its own private
allocator by JSHandle. One synchronous collection pairs each ID with its
actual element, including during pagination. Group C uses the same identity
checks for comparison and inspect self. No cross-world handle conversion or
positional join is required. The 256 KiB baseline retains no ElementHandles.
Distinguish a full load from pushState per ADR 0020 and reject uncertain
matches. Record the public API choice, factory lifetime and failure handling
in the identity ADR with the tree PR.

## Constitution Check

Checked against the [constitution](../../.specify/memory/constitution.md)
and [AGENTS.md](../../AGENTS.md). This round changes documents only. The owner
approves by merging. Team dispatch then uses that approved revision, the named
lanes and evidence for each stable ID. Preserve permissions, Lite independence
and privacy. Use no provider quota or user data. Each group verifies its
requirements and the reviewer checks the corresponding PR.

## Project Structure

- A provides local fixtures and the offline measurement harness under `apps/browser/test` and `apps/browser/scripts`. Publish aggregate results in docs without session content.
- B adds the view, schema and capabilities in `apps/browser/src`. Keep summary, full and transcript titles intact. C adds changes and inspect self. D owns compact inspect, the remaining queries and wait conditions, including MCP trust labels.
- E uses B's byte accounting for diagnostics and images and can proceed alongside C and D. F waits for D and E, compares results, updates the README, MCP guidance, skill, testing docs and host reading guidance where needed. Each PR documents its own protocol changes.
- Keep browser work in the existing Pro helper. Preserve core independence, preview, tabs, UI, packaging, login state and network permissions. Upload, download, drag, resize and cross-frame interaction remain outside this round.

## Measurement design

Use local fixtures for a small form, a 250-row table with repeated names, a
virtual list, a dialog, a reordering single-page app and a page with long
logs. Include Vietnamese text, emoji, long strings and fake refs. Pin Chromium
version, viewport, random seed, filters and final goal. Compare equivalent
workflows, including every continuation and recovery call.

1. Locate row B near the end, open it, edit it and verify the result. Give each row at least three cells and one button. Use enough depth to reach the button. Measure a separate run that exceeds the baseline limit and needs a smaller scope.
2. On the dynamic page, run 20 consecutive small updates including insertions, deletions, reordering and pushState. Verify the result after every step using the prior result as the next baseline.
3. Use a realistic summary control with scoping, batching, known role or cell targets and inspect. Include a direct-action case that needs no observation when the target is already known.

### Compare three hierarchy encodings

The owner selected explicit parent IDs for the product. The other two encodings
are offline controls. Keep the same node IDs, refs, roles, states, escaped text,
sibling order, scope and byte budget across the three renderers.

| Encoding | Example for the same button | How to recover the parent |
|---|---|---|
| Two spaces per level | Four levels of indentation before `10` | Stack of preceding ancestors |
| Numbered position | `1.1.2.2.1 10` | Remove the last path component and look up the prefix |
| Explicit parent | `10<9` | Look up ID 9 directly |

Group A builds an independent reference tree and scripted target sequence.
Include a shallow form, a 32-level chain, the wide table, duplicate labels,
a page break inside a row and edits near the beginning of a list. Reuse the
same edits across all three. Group F compares the production view to the
reference and reports the optional indentation overhead separately.

- Decode each result into ordered edges. Check the selected target against the fixture's expected identity, then repeat after stripping leading whitespace. Preserve escaped label contents. Count correct, wrong and unresolved results separately. A scripted decoder measures structural recoverability. It cannot establish model accuracy.
- Reconstruct the tree across page boundaries, counting repeated ancestor context and all continuation calls. Compare the reconstructed edge set and sibling order to the reference. Report missing, duplicate and incorrect edges.
- Insert a row before the target, move a branch and replace an identical-looking node. Replay each patch against the prior representation. Count changed IDs, rewritten lines, delta bytes, resets and reconstruction failures. Include any required path updates or recomputation in the measurements.
- Report bytes and, when measurable, tokens for each encoding on identical input. Use offline tokenizers only. Label unavailable measurements explicitly. A live model evaluation would require separate permission for provider quota.

### Accounting

After warm-up, repeat each workflow at least ten times per variant. Report
median and p95 latency, call counts, resets and errors. Count the schema once,
then arguments, text, structuredContent, total JSON-RPC bytes and image size
and pixels separately. For SC-004 sum the UTF-8 bytes of all result text in
each workflow, including errors and continuations. Count structuredContent
separately. Also report schema plus arguments plus result text to detect
cost shifted to inputs. Simulate both a text-only client and one retaining
both representations. Record the tokenizer name, version and exact input
definition for measured counts. Never infer billing from bytes or use real accounts.

| MCP coverage | Tools | Checks |
|---|---|---|
| Lifecycle | browser_capabilities, browser_create_session, browser_pages, browser_close_page, browser_close_session, browser_close_all_sessions | Measure metadata and preserve host cleanup |
| Login and HTTP | browser_save_login, browser_logins, browser_forget_login, browser_session_request | Use synthetic state and preserve disclosure limits |
| Page | browser_open, browser_observe, browser_act, browser_wait, browser_inspect | Measure standalone and nested reads, including direct targets |
| Diagnostics | browser_logs, browser_network | Exercise defaults, filtering and continuation |
| Images | browser_capture, visual_compare, visual_compare_native | Separate reports from images and repeat with images disabled |

## Quality gates

Run focused checks per [testing guidance](../../docs/testing.md), the runtime
digest check where affected, `git diff --check`, public-tree and secret checks.
Use scripted providers and close every created session on success and failure.
Keep benchmarks separate from routine checks. Run affected host integration
tests with fake providers when host guidance changes. Full CI runs on promotion.

Recommend the view to capable agents only after SC-001 through SC-006 pass,
all intended targets are correct, both principal workflows avoid an increase
in total text bytes including schema and arguments, and latency is reported.
Otherwise keep the view opt-in, report the gap and address it before claiming
completion. Revert guidance to summary for rollback. Keep protocol defaults
and old clients working. Add no new MCP tools. Shorten existing MCP instructions
before adding guidance, retaining mandatory safety, cleanup and stale-ref
rules within the current limit of fewer than 3072 characters.
