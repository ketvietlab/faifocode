# Proposed browser.v0 observation contract

## Request a view

Advertise each capability in `browser_capabilities`. Keep `summary` as the
default and preserve existing valid requests. Add `view` to `browser_observe`
and to the `observe` object on `browser_open` and `browser_act`. Reject `view`
combined with `detail` or `maxAriaChars`. Honor explicit screenshot requests.

Example with the session and page IDs omitted for brevity.

```json
{"view":{"mode":"tree","depth":4,"maxBytes":8192,"indent":false},"rootSelector":"main"}
```

The outer result carries `snapshotId` (here `s42`), `page.title` and
`visibleNodeCount` for the transcript. The view includes its version (here
`v7`), status and a text field. The text below shows two rows from one table.

```text
1 main
2<1 table "Members"
3<2 row
4<3 rowheader label="Alex"
5<3 cell
6<5 [s42:n1] button "Edit"
7<2 row
8<7 rowheader label="Blair"
9<7 cell
10<9 [s42:n2] button "Edit" disabled
```

## Read the hierarchy

- Each node line starts with `id<parentId`. A scope root has just its ID. Both IDs are positive decimal strings assigned by the worker. In `10<9`, button 10 belongs to cell 9. Following 9, 7 and 2 locates Blair's row and its table. A parent is the nearest retained semantic ancestor inside the scope. Multiple matching roots appear in document order.
- The compact form defaults to `indent:false`. With `indent:true`, prefix two spaces per level. Stripping leading whitespace must preserve every edge. Traverse parents before children and preserve the order of siblings as encountered. Never infer order from the size of an ID. Quote and escape page strings, including line breaks, quotes and control characters. Text resembling a prefix or ref cannot create a node or a command.
- An ID supplies the local value of `key` or `rootKey`. Bind each version to one session, page, document generation and scope. Never reuse a version across those boundaries. Resolve a key only in the matching version. Keep the same ID for a surviving element across reordering and moves within that document. A replacement gets a fresh ID. Reject duplicate definitions, cycles, missing parents and ambiguous identity instead of guessing.
- Only bracketed refs with the matching `expectedSnapshotId` can target nodes by ref. Neither a key, a parent ID nor a numbered path is a click target. Existing scoped role/name and cell targets remain available.
- Request a positional path through `browser_inspect` with `{"query":{"type":"relations","key":"10","version":"v7","relation":"path"}}`. Number roots and siblings from 1 in the filtered scope. For the example, the path for 10 is `1.1.2.2.1`. Return the version with the path. Recompute for the current order on request, reject obsolete versions and report incomplete evidence if positions are unknown. Do not store or transmit paths for every node.

## Select content

- `tree` keeps semantic branches. `outline` stops at named groups. `interactive` retains controls and required ancestors. `subtree` verifies `rootKey` and `baseVersion` against the current view before making the selected branch its own scope. Its root keeps its ID and omits the external parent. `changes` uses the baseline rules below.
- Traverse the DOM and open shadow roots deterministically. Preserve landmarks, headings, named groups, dialogs, tables, rows, cells, lists and controls. Collapse anonymous wrappers. Respect slot assignments and emit descendants only once. Derive parentage from traversal rather than coordinates or ARIA text alignment. Document the limits for frames, closed shadow roots and unrendered virtual rows.
- Extend selection only for the new view. In data tables map `tr` to row, `td` to cell and `th` to rowheader or columnheader according to scope. Respect valid explicit roles. Preserve the legacy `INTERESTING_SELECTOR`, naming, order and default 150 summary slots, and the full path.
- A row has child cells and displays a label only if the author provided one. A cell uses an author label or residual text excluding descendants with their own lines. A display label may differ from the actual accessible name. For example the row name could be “Alex Edit”. Use the button ref in the intended row or an existing cell target. Use exact role/name only when the actual accessible name is known and unique within scope.
- Retain existing state, exclusion, redaction and `visibleOnly` rules. Include only permitted context for ancestors outside the visible area. Never duplicate the ARIA string, styles, bounds or flat node array inside the view. Preserve the underlying evidence for inspection and visual comparison. Mark page-derived MCP content as untrusted, including nested results.

## Bound and continue a read

- Default depth is 4, with roots at 0 and a maximum of 32. Default `maxBytes` is 8192, range 1024–32000. Count serialized UTF-8 JSON for the view including metadata, cursor, escaping and indentation. Measure the MCP envelope separately. Keep characters and lines whole. Flag abbreviated names and allow inspection for details. Return a small error if minimal metadata cannot fit.
- Return version, truncation status and reasons. Mark folded branches by key. A byte or node limit yields `nextCursor`. Return up to 150 nodes per part by default, at most 1000. Process at most 4096 semantic nodes in a scope plus an overflow indicator. On overflow request a narrower scope. Count visible matches before pagination and explicitly mark a lower bound if the total is unknown. Preserve old summary and full limits.
- A continuation keeps IDs and version. Carry the ancestor chain needed at a page boundary as separate context within the byte budget. Repeated context never counts as new nodes. The first new child still names its actual parent even when that parent appeared on another page. If context cannot fit, report the limit and suggest a smaller scope. Never silently promote a child to root.
- Retain at most 1000 actionable ElementHandles per browser page, only for the current snapshot. Revisit earlier positions by identity and order during continuation. Release old handles before allocating the next set. A new result page has a new snapshot ID and invalidates previous refs even if the tree version is unchanged.
- Bind opaque cursors to session, page, document generation, version, scope and filters. Continue only if identity, order and filtered content still match across the entire scope, including undisplayed portions. Otherwise reject the cursor and require a fresh read.

## Identity and lifetime

### Create the allocator before collecting nodes

Use the main frame's main world for both identity and element collection.
Playwright 1.63.0 exposes no world selector on `page.evaluateHandle`. The
browser cursor's isolated CDP world has a separate object lifetime.

1. Before creating any pages, register one [context init script](https://playwright.dev/docs/api/class-browsercontext#browser-context-add-init-script) for new documents, including popups. In the top frame, capture the original WeakMap constructor and uncurried get/set operations before page scripts run. Capture any other intrinsics the allocator needs at the same time. Do not depend on the ordering of multiple init scripts.
2. Install a non-enumerable, non-writable, non-configurable factory under a worker-chosen name on the page global. The factory accepts no inputs and returns a fresh closure around a new private WeakMap and counter on every call. Its name need not be secret. Calling it from page code yields independent state and cannot read, advance or replace the worker's allocator. Never store the worker's closure, map, IDs or element references on the global or DOM.
3. On the first view, invoke the factory using [page.evaluateHandle](https://playwright.dev/docs/api/class-page#page-evaluate-handle). Retain a single JSHandle to this allocator per observed page, separate from snapshot ElementHandles. Use weak keys, no reverse map retaining nodes and no page-supplied IDs. Assign each element its number once per generation. If bootstrap cannot be established, fail the view explicitly and leave legacy reads available. Never initialize from page-modified intrinsics after load.

### Bind a ref to the exact element

Pass the allocator handle into the same synchronous main-world collection
call that visits the DOM. For each retained target, capture its ID, semantic
parent, descriptor and actual element together in one record. Keep the
returned collection by handle. Read the descriptor and extract the element
handle from that same record using public Playwright handle APIs. Do not
re-query by index, pair two traversals by order or serialize the element.
Release temporary handles on success, failure and cancellation.

Before publishing a ref and again before use, verify the exact handle against
the allocator, document generation, current scope, parent chain and semantic
fingerprint. Act only on that handle. Apply the same rule to inspect self.
If rows reorder, a ref must still identify its original element or fail.
Reject a detached, replaced or mismatched target and discard inconsistent
reads. Never recover a match from the same label, position or test ID alone.
Loss of the allocator invalidates its generation and all dependent state.
A fresh allocator starts a new generation even in a surviving document.

Follow [ADR 0020](../../../docs/decisions/0020-browser-page-diagnostics.md).
A main-frame CDP `Page.frameNavigated` full-load ends the document generation.
Discard the baseline, cursors and identity handle on document change, Stop,
page close or session close. `Page.navigatedWithinDocument` including pushState
preserves the generation and allows revalidation. Treat uncertain navigation
as a full load. Neither `documentRevision` nor `invalidate()` alone determines
tree lifetime. Keep existing action ref invalidation and reject observations
interrupted by navigation. No background watcher or journal persistence.

## Build a baseline

Keep one redacted baseline per page, at most 256 KiB of UTF-8 JSON without
handles or refs. The pending and complete representations share that slot.

1. Starting a tree, subtree or reset replaces the old baseline. Verify a subtree root before replacing the baseline. Measure depth from the selected root. A subtree represents just that branch and never implicitly updates its former parent. Outline and interactive reads leave any complete baseline intact and cannot seed changes.
2. Set `baseReady` only after delivering the entire tree or subtree for one version through a continuous cursor chain. A depth fold, omitted content, node overflow or excess baseline bytes prevents readiness. Report the reason and suggest continuation, greater depth or a narrower scope. A tree above 256 KiB can still paginate using a whole-scope digest without storing the oversized tree.
3. For changes require the matching `baseVersion`, document, root, scope and filters. Revisit the whole scope. An incomplete side, including a change under a folded branch, requires reset and can never yield unchanged. If the scope root is gone, return a typed error without refs and ask for a new selection. Never silently expand scope.
4. After a successful delta or unchanged result, atomically replace the baseline with the verified result. Its version becomes the next `baseVersion`. A failed read publishes no new version. A reset must satisfy step 2 before it can seed another changes request.

## Apply changes and act

A successful changes response carries `baseVersion`, `version` and `snapshotId`.

- `unchanged` means semantic content, relationships and order all match.
- `delta` reports removals children first, insertions parents first, moves with parent and position, and updates with replacement fields. Refer to surviving nodes by ID. A position uses the next sibling ID or an explicit end marker. Inserting row 11 before row 7 in the example adds `11<2 row` with `before=7` and its children. Row 7 and its descendants keep all their IDs. Moving a branch changes the moved root's parent or position without rewriting intact descendants. Validate the complete resulting graph and order before applying it.
- `reset` includes a reason and a bounded fresh tree when the baseline is missing, scope or document changes, identity is uncertain, the graph cannot be reconstructed uniquely, or the delta exceeds the budget or a fresh tree's size. Never apply a partial delta.

Every action expires old refs even if the view is unchanged. Return fresh refs
for changed actionable nodes. Resolve other nodes with `self` or use a known
unique role/name or cell. Compare trees by scoped IDs, parents, order, names,
states and content, ignoring transient refs and formatting. Keep action steps,
`then` and observation outcomes separate. Retry only the read after a read
failure. Preserve the ten-step batch cap, navigation restrictions, target
revalidation, origin policy and Stop.

## Queries, checks and diagnostics

- Group C adds `browser_inspect` with `{"query":{"type":"self","key":"6","version":"v8"}}` plus session and page IDs. Keep query mutually exclusive with old selector/target forms. Verify document, element, context, state and version before returning a current snapshot ID and ref for an actionable node, including after unchanged. Preserve the snapshot. On handle exhaustion request a fresh subtree. Never resolve a stale, forged, replaced or foreign key by falling back to its name.
- Group D adds compact inspect for query and fields on request. Find accepts scope, role, name and exact. Relations accepts key, version and parent, children, siblings or path. Extract accepts a table, selected columns and row count. Return ambiguous matches in context without auto-selection. Apply view budgets and cursor rules to text, attributes and truncated details.
- `browser_wait` and `act.then` accept scoped element, state, count and change conditions. Use the dialog role for modals. An immediate check returns pass, fail or unknown with concise redacted expected and observed values. Timeout, Stop, stale state and insufficient data cannot pass. Execute no caller scripts. Label new page-derived wait and then results as untrusted in MCP even when observe is absent or false. Redact both text and structured content, including failures.
- Group logs by kind, level and redacted message with counts, samples and a detail route. Retain 16 KiB network summary pages and add statistics by status and type. Preserve since, cursor, hasMore and dropped. Advance only past accounted records. Compact logs, inspect and comparison replies follow view byte budgets, including stacks and matching results. Keep totals and a detail route when truncating.
- Preserve `image:false` and `saveAs` on capture. Both comparison tools accept `image:false` and offer summary before details. Measure image bytes and pixels separately. Preserve legacy defaults and artifact lifetime.
