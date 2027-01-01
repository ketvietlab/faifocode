# browser.v0 reference

The source of truth is `apps/browser/src/protocol.mjs`; `browser.protocol.schema`
returns the same contract as JSON Schema. Unknown fields are rejected.

## Contents

- [Sessions and pages](#sessions-and-pages)
- [Observe](#observe)
- [Act](#act)
- [Wait](#wait)
- [Logs](#logs)
- [Network](#network)
- [Inspect](#inspect)
- [Capture](#capture)
- [Compare](#compare)
- [Limits](#limits)
- [Error codes](#error-codes)
- [Transports and environment](#transports-and-environment)

## Sessions and pages

`browser.capabilities` `{}` → `protocolVersion`, `engine` (`playwrightVersion`,
`preference` (`auto`|`chrome`|`msedge`|`bundled`|`playwright`), resolved `name` and
`source` (`system`|`faifocode-cache`|`downloaded`|`playwright-cache`) and
`browserVersion` once launched, `isolatedProfile: true`), `methods`, `actions`, `waits`, `limits`,
`hostPolicy.allowedOrigins`, `limitations`.

`browser.protocol.schema` `{}` → JSON Schema for every method's params.

`browser.session.create`
- `viewport` `{width, height}` integers 1–4096 (default 1440×900)
- `deviceScaleFactor` >0, ≤3 (default 1)
- `theme` `light` | `dark` | `no-preference` (default `light`)
- `locale` BCP 47 tag (default `en-US`)
- `reducedMotion` `reduce` | `no-preference` (default `reduce`)
- `allowedOrigins` ≤32 entries: http(s) origins, `loopback`, or `*`; must fit the host ceiling
- `evidenceContext` flat object (string ≤512, number, boolean, null), ≤4096 bytes; copied into every snapshot and capture
- `login` name of a saved login to start from
- `httpBasicAuth` optional strict `{secret}` object. `secret` is the alias of a host-configured
  `type: "http-basic"` entry, with 1–64 letters, digits, dots, dashes or underscores, starting
  with a letter or digit. `browser.capabilities.httpBasicAuth: true` advertises support.
- → `{sessionId, environment, allowedOrigins}`

The Basic alias binds Chromium's answer to a server Basic challenge to the
configured HTTPS origin or HTTP loopback origin. Scheme, host and port must
match and the origin must be allowed by the session policy. The Chromium
context's auth cache ends with the session. Screenshot requests fail with
`BASIC_AUTH_CAPTURE_UNAVAILABLE` and live previews are unavailable in these
sessions. Host HTTP or Playwright credential-level debug tracing must be off.

When the host sets `FAIFOCODE_BROWSER_WINDOW=1`, session creation and capabilities
after launch also report `window.mode` (`window` or `headless`). A headless
fallback reports `window.fallback_reason` (`no-display`, `no-window-engine`, or
`window-launch-failed`).

`browser.login.save` `{sessionId, name}`, `browser.login.list` `{}` (login and secret names,
origins and dates, never values), `browser.login.forget` `{name}`.
Lists of form secrets omit HTTP Basic aliases. Saving a login writes cookies
and storage only and refuses recognized Basic credentials reflected in storage
(`LOGIN_UNSAFE`).

`browser.session.request` — for login endpoints that set cookies
- `sessionId`, `url`, `method` (`GET` default, `POST`, `PUT`, `PATCH`, `DELETE`), `headers`, `json` (not with GET/DELETE), `timeoutMs`
- Rejected headers: `Cookie`, `Host`, `Content-Length`, hop-by-hop, `Proxy-*`
- Redirects are not followed.
- This cookie-sharing HTTP client does not use the Chromium HTTP Basic alias.
- → `{outcome: accepted|rejected, sessionId, url, status, ok, redirected, contentType}`

`browser.session.close` `{sessionId}` → `{outcome: closed, sessionId, blockedRequestCount}`. Deletes the session's snapshots, captures and diffs.

`browser.pages` `{sessionId}` → `{pages: [{pageId, url, openerPageId, documentRevision, allowed}], blockedRequestCount, blockedRequests}` (up to 50 redacted URLs).

`browser.open` `{sessionId, url, waitUntil?, timeoutMs?}` — `waitUntil`: `commit` | `domcontentloaded` (default) | `load` | `networkidle`. Fails with `NAVIGATION_DENIED` if a redirect leaves the policy. → `{sessionId, pageId, url, title, documentRevision}`

The worker allows 20 pages total across its sessions, including pending opens
and popups. `browser.open` at capacity returns `LIMIT_REACHED` with
`details.limit` and `details.openPages` (up to 20 `{sessionId, pageId}` pairs).
Reuse one with a `navigate` action or close an unused page to free a slot.

`browser.page.close` `{sessionId, pageId}` → `{outcome: closed, sessionId, pageId}`

## Observe

`browser.observe`
- `sessionId`, `pageId`
- `maxNodes` 1–1000 (default 300)
- `maxAriaChars` 0–100,000 (default 20,000)
- `includeScreenshot` (default false): adds `captureId` from the same page state
- `label` for the capture file name
- `rootSelector` standard CSS; Playwright engines (`text=`, `xpath=`, `>>`, `internal:`) are rejected
- `excludeSelector` standard CSS; leaves matching subtrees out and omits `ariaSnapshot`
- `visibleOnly` (default false): keep only nodes that intersect the viewport and the visible area of every scroll container around them

Result:
- `snapshotId`, `sessionId`, `pageId`, `documentRevision`, `page {url, title}`
- `environment`, `evidenceContext`, `rootSelector`, `visibleOnly`
- `logs {cursor, errors, errorsSinceObserve, warningsSinceObserve}`: counts only; entries come from `browser.logs`. Observing resets the `SinceObserve` counts.
- `ariaSnapshot` (password and one-time-code values redacted), `ariaSnapshotTruncated`, `ariaSnapshotSha256` (of the full text)
- `nodes[]`: `ref`, `stableId`, `tag`, `role`, `name` (≤200), `level` (headings), `text` (≤300; empty for form fields), `states`, `bounds {x, y, width, height}` (CSS px relative to the root), `clipped`, `styles` (display, position, fontFamily, fontSize, fontWeight, lineHeight, letterSpacing, color, backgroundColor, borderTopWidth, borderTopColor, borderRadius, opacity, overflowX, overflowY)
- `truncated`, `visibleNodeCount`, `subframeCount`, `captureId?`

For HTTP Basic sessions, the worker redacts node text and accessible names
before enforcing the response limits. Values too large to read whole within
the collection bounds are replaced with `[redacted]`.

States: `enabled`/`disabled`, `checked`, `mixed`, `expanded`/`collapsed`, `selected`, `pressed`, `current`, `required`, `readonly`, `invalid`, `focused`.

`<details>` is a `group`; its `<summary>` is a `button` with `expanded`/`collapsed` from the `open` state.

Hidden, `aria-hidden`, `inert`, zero-size and `role=none` (non-focusable) elements are omitted. Open shadow roots are included; subframes are not.

### Semantic views

`browser.capabilities.observation.views` lists the supported modes. Send
`view` to `browser.observe` or under `observe` in `browser.open` or `browser.act`.
The options `rootSelector`, `excludeSelector`, `visibleOnly`, `maxNodes` and
`includeScreenshot` work with a view. A view is mutually exclusive with `detail`
and `maxAriaChars`. The response retains `snapshotId`, `page.title` and
`visibleNodeCount`. The `view` object supplies `mode`, `version`, `status`,
`reasons`, `nodeCount`, `text` and, when applicable, `context` and `nextCursor`.
The worker retains detailed comparison evidence for the observation's CSS scope.

- `tree` reads semantic branches. `outline` folds named groups, regions,
  dialogs, forms, navigation and tables. `interactive` keeps controls and their
  semantic ancestors. `subtree` starts at a shown decimal `rootKey` (a string)
  from the current `baseVersion`. It measures depth from that root.
- Each root line starts with its ID. Children start with `id<parentId`. Lines
  with a bracketed ref can be used with the response's `snapshotId`. Row and
  cell display labels help identify the right control in context. Use the
  control's ref or the existing cell target to act. Quoted fields escape
  control characters and punctuation that could look like a ref or node prefix.
- `depth` defaults to 4 (0–32). Depth 0 shows roots. `indent` defaults to false.
  `maxBytes` limits serialized UTF-8 JSON for `view` (8192 by default,
  1024–32000). It covers ancestor context and cursors. `maxNodes` defaults to
  150 and caps at 1000 per page. A `folded` line identifies a depth or outline
  boundary. `abbreviated` marks a clipped display label. Use a ref with
  `browser.inspect`, or a CSS selector, for further evidence.
- Continue with `view: {mode: "tree", cursor: previous.view.nextCursor}`
  (replace `tree` with the current mode). Omitted options inherit the current
  view settings. Continuation keeps the version, IDs and order. `context`
  carries ancestors of the first new node. A new observation or action
  expires old refs. Document loads, Stop and closure discard the version.
  A change to the scoped identities, order or content invalidates continuation.
- A scope inspects up to 4096 semantic nodes. `scopeNodeLimit` and
  `visibleNodeCountIsLowerBound` indicate overflow. Narrow `rootSelector` or
  expand a smaller subtree. `scopeContentLimit` indicates a label exceeded the
  collection limit, so the scope cannot be verified for continuation. A
  control only gets a ref when its target context can be verified. Increase
  `maxBytes` or narrow scope if ancestor context and a single node exceed the
  budget (`VIEW_BUDGET_TOO_SMALL`).
- Parentage follows the composed DOM in the main frame, including open shadow
  trees and assigned slots. Closed shadow roots, subframes and unrendered
  virtual rows are outside this view. `visibleOnly` may supply role and IDs
  for off-viewport ancestors of visible descendants.

#### Compare successive views

Read a tree or subtree until `baseReady` is true, then send
`view: {mode: "changes", baseVersion: previous.view.version}`. The worker keeps
one redacted baseline per page, up to 256 KiB. A new tree or subtree replaces it.
Outline and interactive reads leave it intact. `baseReason` explains why a read
cannot seed changes. Follow `nextCursor` for continuation, increase depth for a
folded tree, or narrow the scope for omitted content or a baseline limit.

A changes reply includes `baseVersion`, `version`, `snapshotId` and one status.

- `unchanged` confirms the complete scoped tree has the same nodes, fields and
  order. The reply creates a new snapshot and expires previous refs.
- `delta` carries `delta.remove` (keys, children first), `delta.insert` (node
  records, parents first), `delta.move` (`{id, parentId, before}`) and
  `delta.update` (`{id, fields}`). Node records contain string IDs, `parentId`,
  `role` and optional `name`, `label`, `states` and `actionable`. Updates replace
  the node's fields other than ID and parent. Every insertion and move has a
  `before` anchor in its final sibling list. `null` marks the last sibling or,
  as `parentId`, the root list. Detach removals and moved positions, then
  resolve anchors around surviving siblings in their original relative order.
  Validate uniqueness, parents and order before accepting the reconstructed
  tree. The optional `refs` map supplies new refs for changed actionable keys.
- `reset` carries a bounded fresh tree in `text` with the usual tree fields,
  `treeStatus`, and a `resetReason`. Replace the model and keep following any
  cursor using `mode: "changes"`. A reset can seed changes once `baseReady` is
  true. If an old subtree root or scope cannot be verified, read a fresh tree
  in the intended scope and select a current root.

Use the resulting `version` for the next changes request after a successful
delta or unchanged reply. The worker compares a patch that fits the byte
budget with the whole fresh tree before applying pagination. Same-document
navigation allows scope revalidation. Full document loads discard the baseline
and node identities.

Use `browser.inspect` with `query: {type: "self", key, version}` to recover a
current ref for a key, including keys without a new ref in a delta or unchanged
reply. Pass the current result's version and omit legacy inspect options.
The result preserves `snapshotId` and returns `nodeRef` when `actionable` is true.
Use that snapshot ID with the ref. If the element, scope or version has changed,
read again. At the 1000-handle limit, `VIEW_HANDLE_LIMIT` asks for a fresh subtree.

#### Query the current view

The other queries also take the current `version` and read the whole scope of
that view, including branches folded by depth. A changed scope returns
`STALE_VIEW`. They keep the snapshot and match redacted text only.

| `query.type` | Fields | Returns |
|---|---|---|
| `find` | `role` and/or `name`, `exact?` (default true), `rootKey?` | `matches` keys and `text` with each match, its ancestors and the cells of its rows. Only matches carry refs. Rows and cells match by label. Nothing is chosen among duplicates. |
| `relations` | `key`, `relation`: `parent`, `children`, `siblings` or `path` | `text` with refs, or `path`: the current 1-based position such as `1.2.3`, counted among roots and siblings of the scope. A path is never an action target. |
| `extract` | `key` of a table or grid, `columns` (header text or 1-based number, up to 16), `rows?` | `rows: [{key, values}]` without the header row; `null` marks a missing cell. No refs: resolve a key with `self`. A header or data cell spanning rows returns `UNSUPPORTED_TABLE`. |

Replies carry `status` (`complete`, `truncated` or `unknown`) and `reasons`,
within `maxBytes` (default 8192, 1024–32000). Pass `nextCursor` as `cursor` with
the same query. `scopeNodeLimit`, `unrenderedRows` or abbreviated text mean the
answer may be incomplete. A `path` under `scopeNodeLimit` is omitted. Rows a
paginated page has not loaded need a click and a new view.

## Act

`browser.act` `{sessionId, pageId, expectedSnapshotId?, action | actions, then?, settle? (default true), observe?}`

Pass exactly one of `action` or `actions`.

- A node action's `target` is a `ref` (with `expectedSnapshotId`), `{role, name?, exact?, in?}`
  or `{cell: {row, column}, in?}`; `in` is standard CSS. Errors: `TARGET_NOT_FOUND`,
  `AMBIGUOUS_TARGET`. `fill` takes `value` or `secret`. `type` `{text}` goes to the focused element.
- `actions`: 1–10 node actions (and `scroll`) of one snapshot, in order; not `navigate`, `history` or `reload`. Every ref is checked before the first one runs, and each element again before its step. The first failure, or a new document with steps left, stops the batch. Nothing is retried.
- `then`: a wait condition (below), waited for after the actions. Skipped when the batch stopped.
- `observe: true`: the result carries a summary snapshot in `observation`.
  Pass `observe: {view: {mode: "tree"}}` for a view. A read failure appears in
  `observation.error` after the action outcome.
- A batch result adds `steps: [{type, outcome: applied|failed|skipped, target?, code?, message?}]` and, when stopped, `outcome: stopped` and `stopped: {code, message}`. Read `outcome` before going on.

`browser.open` accepts the same `observe` options.

| `action.type` | Fields | Needs snapshot |
|---|---|---|
| `click` | `target`, `timeoutMs?` | yes |
| `fill` | `target`, `value` (string), `timeoutMs?` | yes |
| `press` | `target`, `key` (e.g. `Enter`, `Control+A`), `timeoutMs?` | yes |
| `hover` | `target`, `timeoutMs?` | yes |
| `check` | `target`, `checked?` (default true), `timeoutMs?` | yes |
| `select` | `target`, `value` or `values` (option value or label), `timeoutMs?` | yes |
| `scroll` | `target?`, `deltaX?`, `deltaY?` | only with `target` |
| `navigate` | `url`, `waitUntil?`, `timeoutMs?` | no |
| `history` | `direction` (`back` \| `forward`), `waitUntil?`, `timeoutMs?` | no |
| `reload` | `ignoreCache?` (default false), `waitUntil?`, `timeoutMs?` | no |

`target` is `{nodeRef}`. Default action timeout is 10 s. `history` traverses the page's own session history, including `pushState` entries, which fire `popstate` without reloading; at either end it does nothing. `reload` with `ignoreCache` refetches every subresource, for example a stylesheet the HTTP cache still serves.

→ `{outcome: applied, sessionId, pageId, url, documentRevision, navigation, openedPages, dialogsDismissed, logs, requiresObservation: true}`

- `navigation`: `full-load` (a new document was committed), `same-document` (pushState, replaceState, fragment or history traversal within the document), or `none`
- `logs`: the same counts as observe; `errorsSinceObserve` counts errors since the latest observation

## Wait

`browser.wait` `{sessionId, pageId, condition, timeoutMs? (default 10 s)}`

- `{type: "load", state?: domcontentloaded|load|networkidle}`
- `{type: "text", text, exact? (default false, substring), state?: attached|detached|visible (default)|hidden}`
- `{type: "url", equals}` or `{type: "url", startsWith}` (exactly one)
- `{type: "settled"}`

→ `{outcome: satisfied, conditionType, url, documentRevision}`. Waiting does not invalidate the snapshot.

### Checks

Four conditions check a `target` `{role, name?, exact? (default true), in?}` among
visible elements. Use role `dialog` or `alertdialog` for modals.

- `{type: "element", target, present? (default true)}`
- `{type: "state", target, state: enabled|disabled|checked|unchecked|expanded|collapsed|selected|pressed}`: exactly one match
- `{type: "count", target, equals}` or `{type: "count", target, min?, max?}`
- `{type: "change", target, from}`: the text or field value of the one match differs from `from`, as read before

A check waits until it passes, or answers from one read with `immediate: true`.
It returns `check: {status: pass|fail|unknown, expected, observed, reason?}` and
`outcome`: `satisfied` (pass only), `not_satisfied` or `unknown` when immediate,
`timed_out` after waiting. In `act.then` the same result is under `then`, with a
10 s wait. Evidence is incomplete, and answers `unknown`, when the document is
loading or anything in the `in` scope (the whole body without it) or around a
match is `aria-busy`, a count or absence covers unrendered rows or set
items, more than one element matches a state or change, the state is not exposed,
or `in` matches nothing. Narrow with `in` on a page that is always busy
somewhere. `expected` is `[redacted]` when the page was never read. Subframes are not read. MCP marks these results as
untrusted website content.

## Logs

`browser.logs` `{sessionId, pageId, since?, levels?, kinds?, limit?, detail?, maxBytes?}` — read-only; does not invalidate the snapshot.
- `levels` ⊆ `error`, `warning`, `info`, `log`, `debug`
- `kinds` ⊆ `console`, `pageerror` (uncaught exception), `unhandledrejection`, `requestfailed` (network failure), `http` (status ≥ 400)
- `since` a previous `cursor`; `limit` 1–500 (default 100)
- Default `detail: "full"` → `{sessionId, pageId, entries, cursor, hasMore, dropped}`
- Entry: `seq`, `kind`, `level`, `text` (≤2000), `source {url, line, column}` (1-based) or null, `stack?` (≤4000), `count`, `time`

Consecutive identical entries collapse into one with `count`. A repeat moves the
entry past older cursors and its count stays cumulative. The page keeps its latest
500 entries across navigations. `dropped` reports evictions newer than `since`
before filtering. It is an upper bound when repeats left gaps in the sequence.

With `detail: "summary"` (also selected by `maxBytes` on its own), `groups` replaces
`entries`. Each group has `kind`, `level`, `text`, `count` and `sample {seq, source?}`.
Groups combine matching records within the current page by kind, level and redacted
message. The default budget is 8192 bytes. `maxBytes` accepts 1024–32000 and
measures the UTF-8 JSON result including metadata. With `detail: "full"` and
`maxBytes`, the budget applies to entries and their stacks. An oversized first
group or entry is abbreviated and flagged `truncated: true`.

To read a sample, call `browser.logs` with `since: sample.seq - 1`, `limit: 1` and
`detail: "full"` while the record remains in the buffer. Omit `maxBytes` to get
the full stored fields. For continuation, pass `cursor` as `since` with the same
filters while `hasMore` is true. `limit` counts records before grouping. The
cursor advances past the last included record, or through remaining nonmatching
records when drained.

## Network

`browser.network` `{sessionId, pageId, since?, detail?, urlContains?, methods?, resourceTypes?, failedOnly?, limit?}` — read-only, finished requests of the page.
- `methods` upper-case (`GET`, `POST`, …); `resourceTypes` Playwright types (`document`, `stylesheet`, `script`, `fetch`, `xhr`, …)
- `failedOnly` keeps network failures and status ≥ 400; `limit` 1–1000 (default 100)
- → `{sessionId, pageId, entries, cursor, hasMore, pendingRequests, dropped, statistics}`
- Entry: `seq`, `method`, `url` (redacted), `resourceType`, `status` (null on failure), `failure?`, `responseBodyBytes`, `durationMs`, `startedAt`

Pages are ordered by ascending `seq`. Pass `cursor` as the next `since` on the same
page with the same filters. When `hasMore` is true, the cursor is the last emitted
sequence. When the query is drained, it advances through newer nonmatching entries
as well. Start from your original `since` if you change filters. `dropped` counts
entries newer than `since` that aged out of the 1000-request buffer, before filtering.
`statistics.byStatus` and `statistics.byType` count the emitted requests.
Status buckets use the HTTP code, `failed` for a network failure, or `unknown`
when no status was available.

The default `detail: "summary"` caps the compact result JSON at 16 KiB in UTF-8,
including page metadata. A request too large to fit on its own has shortened
`url` and `method` fields and `truncated: true`. Filters use the original stored fields.
With `detail: "full"`, a request too large for the budget is returned alone with
its complete redacted fields. Retrieve a specific truncated request with
`since: entry.seq - 1`, `detail: "full"`, and `limit: 1` while it is still retained.
MCP returns the result in both structured and text content. Network diagnostics
omit bodies and headers in both detail modes.

## Inspect

`browser.inspect` `{sessionId, pageId, selector | target, expectedSnapshotId?, fields, maxElements?}` — reads named fields; never runs caller script and does not invalidate the snapshot.
- Exactly one of `selector` (standard CSS, may address `html` or anything outside an observation root) or `target {nodeRef}` (needs the latest `snapshotId`)
- `fields` 1–32 of `attributes`, `scroll`, `value`, `bounds`, `text`, `computedStyle:<property>` (camelCase, kebab-case or `--custom`)
- `maxElements` 1–50 (default 10)
- → `{sessionId, pageId, selector | nodeRef, matchCount, elements, truncated}`
- Element: `index`, `tag`, `id?`, then per field: `attributes` (≤64, values ≤500), `scroll {top, left, width, height, clientWidth, clientHeight}` (the document's for `html`), `value` (form fields; `checked`, `values` when relevant; null otherwise), `bounds`, `text` (≤1000), `computedStyle {property: value}`

Password, one-time-code and payment-card fields return `value: "[redacted]"` and omit the `value` attribute.
For HTTP Basic sessions the worker redacts complete field values before applying
display limits. A field too large to read safely returns `[redacted]`.

`compact: true` bounds the reply to `maxBytes` (default 8192). `maxElements` is
then the page size, at most 1000 matches are scanned, secrets are redacted in
every string, and a shortened element says `abbreviated`. Pass `nextCursor` as
`cursor` with the same arguments; changed content returns `STALE_VIEW_CURSOR`.
Read without `compact` for the detail. Without it the reply is unchanged.

## Capture

`browser.capture` accepts `sessionId`, `pageId`, and optional `label`, `fullPage`,
`selector`, `target` with `expectedSnapshotId`, `mask`, `annotate`, `saveAs`,
`overwrite` and `image`. The default captures the viewport with animations disabled
and caret hidden. The result includes `captureId`, `sessionId`, `pageId`,
`snapshotId` (null), `mediaType`, `width`, `height` (device px), `sha256`, `url`,
`documentRevision`, `actionSequence`, `environment`, `evidenceContext`,
`recordedAt` and `path` when exposed. `saveAs` writes a PNG that outlives the
session and reports `savedAs`. With `image: false`, MCP returns the capture
metadata without the PNG attachment.

## Compare

`visual.compare` `{reference: {snapshotId, captureId}, candidate: {snapshotId, captureId}, label?, policy?, detail?, maxBytes?, image?}`

Both comparison tools accept `image: false` to omit the MCP image attachment.
The raster metrics and session-owned diff artifact remain available. Omit
`image` or pass `true` for the usual image delivery and pixel limit.

`detail: "summary"` returns totals and raster metrics with findings and matching
details omitted. Its default budget is 8192 bytes. `maxBytes` (1024–32000)
caps UTF-8 JSON report bytes regardless of image delivery. With full detail
(the default), it keeps as many findings and matching pairs as fit, in order.
The report preserves `findingsTotal`, `matchedCount` and counts by kind and severity.
`findingsTruncated` and `matchingTruncated` flag omitted details. If needed,
`policyTruncated` and `raster.diffPathTruncated` flag omitted metadata. Repeat
the comparison with `detail: "full"` and a larger budget, or omit `maxBytes`
to recover the details under the existing `policy.maxFindings` cap.

On Windows file modes have no effect: captures, comparison images and other
files this server writes follow the permissions of the temporary directory.

`visual.compare.native` compares a browser reference with a native-app PNG. Its
`candidate` has `{path, viewport: {width, height}, deviceScaleFactor, theme}`.
Create the capture directory at `${TMPDIR}/faifocode-browser-native-${UID}` with
mode `0700` and write the PNG there as the current user. The service rejects
symlinks, files outside that directory, files over 20 MB, and mismatched
viewport, scale or theme. It returns raster evidence only: it cannot infer Qt
accessibility, text or computed styles from a PNG. Set
`policy.maxPixelMismatchRatio` to the requested threshold, for example `0.05`.
The source PNG remains owned by the caller; closing the browser session deletes
the comparison diff but does not remove that source file.

On Windows the directory is `%TEMP%\faifocode-browser-native-user`. The owner and
access list of the directory, of every folder below it that leads to the PNG and
of the PNG are checked instead of a mode: each must be owned by the current user
(or the default owner of its token) and grant access to nobody but that user,
SYSTEM and Administrators. Name the PNG by a path below the directory: a link or
other reparse point anywhere between the two is refused, also one that points back
inside. The access list of the PNG is read from an open handle together with its
SHA-256, and the image is used only when its bytes have that hash. A refusal
for another account's access names the `icacls` command, for PowerShell, that
makes the item private. Write or copy the PNG into the directory; a moved file
keeps the access list it had. When the lists cannot be read (Windows PowerShell
missing, restricted or slower than 60 seconds) the capture is refused. The first
comparison on a busy machine can take tens of seconds.

Each capture must match its snapshot's session, page, document revision and action sequence (`EVIDENCE_MISMATCH` otherwise).

Policy (all optional):

| Field | Default | Notes |
|---|---|---|
| `geometryTolerance` | 1 | CSS px per bound |
| `pixelThreshold` | 0.1 | pixelmatch color threshold 0–1 |
| `maxPixelMismatchRatio` | 0.05 | of compared (non-ignored) pixels |
| `styleProperties` | 11 visual properties | subset of node `styles` keys |
| `ignoredRegions` | `[]` | CSS px rectangles, relative to the compared surface |
| `rasterRegions` | none | `{reference, candidate}` CSS px crops, positive size |
| `allowViewportWidthMismatch` | false | needs equal raster regions and equal viewport heights |
| `pairRepeatedGroups` | true | pair same role/name groups in order (confidence 0.5) |
| `maxFindings` | 200 | 1–1000 |
| `includeMatching` | false | adds `matching` pairs with strategy/confidence |

Environment keys that must match: `viewport`, `deviceScaleFactor`, `theme`, `locale`, `reducedMotion`, `browserEngine`, `browserVersion`.

Result:
- `status`: `passed` | `failed` | `blocked` (`environmentMismatch` lists keys)
- `policy` (resolved), `summary {errors, warnings, byKind}`, `matchedCount`, `matching?`
- `findings` (errors first), `findingsTotal`, `findingsTruncated`
- `raster {width, height, scale, differentPixels, comparedPixels, ignoredPixels, mismatchRatio, diffId, diffSha256, diffPath (JSON-RPC only)}`

Node pairing order: unique `stableId` on both sides → unique role+name → equal-sized role+name groups in document order. Unmatched generic nodes without a stable id are not reported.

Finding kinds: `accessibility-tree` (`expectedSha256`, `actualSha256`, `firstDifference {line, expected, actual}`), `missing-element`, `extra-element` (warning), `semantic`, `text`, `geometry` (`delta`), `clipping`, `style` (`property`, `expected`, `actual`).

## Limits

| Limit | Value |
|---|---|
| Viewport side | 4096 |
| Device scale factor | 3 |
| Nodes per observation | 300 default, 1000 max |
| ARIA snapshot chars | 20,000 default, 100,000 max |
| Log entries kept per page | 500 (100 per read by default) |
| Network entries kept per page | 1000 (100 per read by default) |
| Inspected elements | 10 default, 50 max |
| Timeout | 120,000 ms max |
| Findings | 200 default, 1000 max |
| Allowed origins per session | 32 |
| Evidence context | 4096 bytes |
| MCP inline image | 4,000,000 pixels (`FAIFOCODE_BROWSER_MAX_IMAGE_PIXELS`) |

## Error codes

| Code | Raised by |
|---|---|
| `INVALID_PARAMS` | schema validation (`details.issues[{path, message}]`) |
| `INVALID_ARGUMENT` | semantic argument checks (selector syntax, headers, url condition) |
| `METHOD_NOT_FOUND` | unknown method |
| `SESSION_NOT_FOUND`, `PAGE_NOT_FOUND` | unknown or closed ids |
| `PAGE_CLOSED` | the user closed the Chrome window or tab |
| `BROWSER_UNAVAILABLE` | no installed Chrome/Edge and Chrome for Testing is missing and cannot be downloaded, or `FAIFOCODE_BROWSER_ENGINE` names a missing or invalid engine; or the browser could not start its sandbox (`data.reason` `sandbox`) |
| `BROWSER_DISCONNECTED`, `BROWSER_LAUNCH_FAILED`, `SESSION_CREATE_FAILED`, `PAGE_CREATE_FAILED` | engine lifecycle |
| `ORIGIN_NOT_PERMITTED` | session origins exceed the host ceiling |
| `NAVIGATION_DENIED`, `REQUEST_DENIED` | URL or final page outside the session policy |
| `NAVIGATION_FAILED`, `REQUEST_FAILED` | network or load failure |
| `OBSERVATION_ROOT_NOT_FOUND`, `OBSERVATION_FAILED` | observe |
| `INSPECTION_FAILED` | inspect |
| `STALE_SNAPSHOT`, `NODE_NOT_FOUND`, `NODE_CHANGED` | fencing |
| `ACTION_FAILED`, `UNSUPPORTED_ACTION`, `WAIT_FAILED`, `TIMEOUT` | act and wait |
| `CAPTURE_FAILED`, `ARTIFACT_NOT_FOUND` | capture and artifacts |
| `WINDOW_MINIMIZED` | restore the Chrome window before capturing the page |
| `SNAPSHOT_NOT_FOUND`, `CAPTURE_NOT_FOUND`, `EVIDENCE_MISMATCH`, `INVALID_RASTER_REGION`, `CAPTURE_DIMENSION_MISMATCH` | compare |
| `ENGINE_ERROR`, `INTERNAL_ERROR` | unexpected; message is redacted to one line |
| `SECRET_NOT_FOUND`, `SECRET_INVALID`, `SECRET_ORIGIN_MISMATCH` | Basic alias is absent, wrong type, malformed, or differs from the allowed origin |
| `BASIC_AUTH_UNAVAILABLE` | credential-level tracing is enabled or the Chromium adapter cannot fence challenges |
| `BASIC_AUTH_CAPTURE_UNAVAILABLE`, `LOGIN_UNSAFE` | a Basic session requested a capture, or recognizable credentials were found in storage |

For `browser.open` and the `navigate` action, a main-document HTTP 502 fails with
`NAVIGATION_FAILED`. When the worker's proxy records that it could not reach the
destination, the error names the origin and includes the connection cause.

## Transports and environment

JSON-RPC (`node src/cli.mjs`): one JSON-RPC 2.0 message per line. Notifications get no response. Integer codes: `-32700` parse, `-32600` invalid request, `-32601` method not found, `-32602` invalid params/argument, `-32603` internal, `-32000` other browser errors; the string code is in `error.data.code`. `server.shutdown` drains in-flight requests, closes the browser and exits.

Engine environment: `FAIFOCODE_BROWSER_ENGINE` (`auto` default: Chrome, then Edge, then Chrome for Testing), `FAIFOCODE_BROWSER_CACHE` (Chrome for Testing directory), `FAIFOCODE_BROWSER_DOWNLOAD=0` (never download).

MCP (`node src/mcp.mjs`): tools listed in SKILL.md. Results carry the JSON as text and as `structuredContent`; observe-with-screenshot, capture and compare add a PNG image block. Errors are `isError: true` with `{code, message, data?}`.

Environment variables (read by both transports):

| Variable | Default | Meaning |
|---|---|---|
| `FAIFOCODE_BROWSER_ALLOWED_ORIGINS` | `loopback` | host origin ceiling |
| `FAIFOCODE_BROWSER_ARTIFACTS` | per-process temp directory | captures and diffs |
| `FAIFOCODE_BROWSER_MAX_IMAGE_PIXELS` | 4,000,000 | MCP inline image cap |
