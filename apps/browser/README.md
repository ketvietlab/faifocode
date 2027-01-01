# Canonical browser server

The browser.v0 server. It is not linked into FaifoCode and does not read Atlas
manifests; a caller supplies ordinary HTTP(S) URLs. macOS Release builds bundle it
as a separate helper runtime (see [Bundled runtime](#bundled-runtime)).

The prototype validates three ideas:

1. Models act through a small canonical API rather than Playwright objects.
2. Every action targets a node reference from the latest observation, so stale
   references fail instead of being silently re-resolved to another element.
3. Browser-to-browser comparison combines semantic nodes, rendered geometry, selected computed
   styles, accessibility output, and raster evidence. A screenshot score cannot
   override structural findings.

For native Desktop fidelity review, `visual.compare.native` accepts a PNG made
by the native app in a private per-user temporary directory. It checks matching
viewport, display scale and theme, then reports raster mismatch only. Browser
and native screenshot pixels may differ because of font rasterization and window
chrome; crop matching content regions with `rasterRegions` before interpreting
the score. No arbitrary local file can be loaded through this API.

## Runtime

Node.js is an implementation choice, not part of the wire contract.
Playwright (`playwright-core`) controls a dedicated Chromium-family browser
process with a fresh temporary profile. A future broker can
be implemented in C++, Rust, or Go and retain the same JSON-RPC messages while
keeping this process as a replaceable browser worker.

Every conversation starts a server, and most never open a browser. Playwright and the origin
proxy, which needs `node:http`, are therefore loaded at the first session (`src/load-part.mjs`) and
not at the start. Import neither at the top of a module that `src/mcp.mjs` reaches. Unused, a server
takes about 46 MB on macOS instead of 132 MB; Node alone takes 13 MB. The first session waits some
0.2 seconds longer, and a part that cannot be loaded is reported as `BROWSER_UNAVAILABLE` with the
reason `load`; the next session tries again.

`src/protocol.mjs` is the single source of the `browser.v0` contract. Every
transport goes through `BrowserService.dispatch`, which validates parameters
and limits before the engine sees them. `browser.protocol.schema` returns the
same contract as JSON Schema for non-Node implementations. Selectors are
standard CSS only; Playwright selector engines are rejected.

Install and verify:

```sh
cd apps/browser
npm ci
npm test
```

## Browser engine

No browser is bundled. At the first session the server picks, in order:

1. installed Google Chrome,
2. installed Microsoft Edge,
3. Chrome for Testing in `FAIFOCODE_BROWSER_CACHE` (default
   `~/Library/Application Support/Ketsuite/FaifoCode/browser-runtime/chrome` on macOS,
   `$XDG_DATA_HOME/Ketsuite/FaifoCode/browser-runtime/chrome` on Linux), downloaded on
   first need and checked against pinned hashes (see below).

`FAIFOCODE_BROWSER_ENGINE` overrides the order: `auto` (default), `chrome`,
`msedge`, `bundled` (Chrome for Testing only), or `playwright` (Playwright’s own
Chromium from `npm run install:browser`, from a source checkout only: nothing checks those files, so the
packaged runtime refuses it). An explicit engine never
falls back. `FAIFOCODE_BROWSER_DOWNLOAD=0` forbids the download. When no engine is
usable, `browser.session.create` fails with `BROWSER_UNAVAILABLE` and a message
naming what is missing. The user’s personal browser profile is never used.

`browser.capabilities.engine` reports `preference`, the resolved `name` and
`source`, and `browserVersion` after launch. Session environments include
`browserEngine` and `browserVersion`; comparisons require both to match.

Tests use the same selection; run them against Playwright’s Chromium with
`npm run install:browser` and `FAIFOCODE_BROWSER_ENGINE=playwright npm test`.

### Chrome window

Set `FAIFOCODE_BROWSER_WINDOW=1` to show the agent's browser in a Chrome, Edge, or
Chrome for Testing window. The headless browser and the FaifoCode tab remain the
default. Window mode uses the same temporary profile, per-session proxy and
viewport settings. The development-only `playwright` engine runs headless.

Opening a session or a page through the worker leaves the current app in front.
When a website opens its own popup or new tab, Chromium can bring its window
forward. Site-created tabs and popups remain available to the session.
Playwright's Chromium page creation is adapted at its CDP connection, including
the temporary pages it uses for saved logins. Verify this adapter when upgrading
the pinned Playwright version.

When requested, window mode reports `window.mode` (`window` or `headless`) in
the session response, capabilities after launch, and `browser_tab.worker.state`.
In headless fallback it also reports `window.fallback_reason` (`no-display`,
`no-window-engine`, or `window-launch-failed`). The daemon state marks pages
with native windows as `windowed: true`. The daemon can send
`browser_tab.worker.show_window` with `{ "page_id": "..." }` to bring an allowed
window's page forward on the user's request.

Linux needs an X11 or Wayland display for window mode. On Windows it needs a
desktop session, such as the user's sign-in or Remote Desktop session.

On macOS, Chrome can keep processing input and painting to the FaifoCode tab
when its window is covered or minimized. A minimized window can fail to produce
a fresh screenshot. The worker reports `WINDOW_MINIMIZED` and leaves the window
minimized. Restore it before requesting a new capture.

The Chrome window draws the agent's cursor and action label. The host can name
the provider with `FAIFOCODE_BROWSER_PROVIDER` using its provider ID. The label
uses the action name only. Agent observations, captures and visual comparisons
exclude the cursor. The FaifoCode tab's live picture includes it directly.

## The downloaded browser

`src/chrome-for-testing.json` pins the revision of `playwright-core` and, for each platform, the size
and SHA-256 of the archive and one SHA-256 of the files it unpacks to: their paths, kinds, contents,
link targets and whether they may be run.

- **Download.** It goes to a folder of its own in the cache. The archive is checked before it is
  unpacked and the files before they are moved into place. A failed check or connection is tried
  three times. What an interrupted download left is removed by the next one.
- **Every use.** All files in the cache are read again (about 0.3 s for 375 MB on an M1 Pro, from
  disk as well). A browser that does not match is not started but downloaded again. If a program
  still runs from it, nothing is deleted and the session fails with a message that says so.
- **Environment.** Another cache folder is subject to the same pins, and so is another download host.
- **Updating.** Run `node scripts/update-browser-pins.mjs` in the change that updates
  `playwright-core`; a test fails until then. `--check` downloads everything again and compares.
  Google publishes no SHA-256 for these archives: the script compares the MD5 its storage reports,
  and the pins are trusted from review onwards.

FaifoCode versions before the pins use the same folder. They start a browser because it has an
`INSTALLATION_COMPLETE` marker, and replace one without it in place. This version writes the marker
for them and never relies on it. Both take the same install lock, so one waits while the other
downloads.

Limits: a program of the same user can still change a file between the check and the start.
Installed Chrome and Edge are the user's own and are not checked.

## Sandbox

Every browser runs with its sandbox, and no option or variable turns it off. After the start a blank
page is opened to see that pages work. If the system refuses the sandbox, the session fails with
`BROWSER_UNAVAILABLE` and `data.reason` `sandbox`; FaifoCode does not try again without it.

On Linux the sandbox needs unprivileged user namespaces. Ubuntu 24.04 and later allow them only to
programs that an AppArmor profile names. Measured on Ubuntu 24.04.5 with
`kernel.apparmor_restrict_unprivileged_userns=1`:

| Browser | Started by a shell | By a service with `NoNewPrivileges`, as the packaged daemon |
| --- | --- | --- |
| Google Chrome 158 | works | works |
| Microsoft Edge 158 | works | fails: its package and Ubuntu both bring a profile, and the two cancel each other |
| Chrome for Testing 153 | fails | fails |

Install Google Chrome there. With that setting at 0 all three work.

Known limit: Settings reports the browser tools as ready without starting a browser, so on a Linux
computer that refuses the sandbox the error appears with the first session.

## What a browser leaves on disk

Each launch works in a folder of its own, `<temp>/faifocode-browser-run-XXXXXX`, which holds the
profile, Playwright's files and `owner.json`, a record of the server and the Chrome that use it.

- **Normal end.** Fifteen seconds after its last session closes, the browser is closed; the
  next session starts another. SIGINT, SIGTERM, SIGHUP or the end of the MCP connection close it
  as well, for up to 30 seconds. Once Chrome has exited its folder is removed, and with it the
  `com.google.Chrome.*` folder in which Chrome keeps its socket.
- **Killed server or browser.** What cannot be removed then is removed by the next start of a
  server, once neither process of the record is alive and, on macOS and Linux, no process was
  started with the folder. The second check covers a server killed before it recorded Chrome's PID.
- **No copies of the app.** On macOS Chrome copies its bundle to `code_sign_clone.*` for each run,
  and a killed Chrome leaves the copy. These browsers start with `MacAppCodeSignClone` disabled.

Only folders with this record are ever removed. The user's Chrome, its copies and its profiles
have none, and the browser of another server that still runs is recognized as alive.

Limits: what a killed run left stays until a server starts again. A process that got the PID of an
ended one delays the removal to a later start. Leftovers of versions before this one, and of
other programs, carry no record and stay. On Windows the profile's `lockfile` stands in for
Chrome's PID, which its lock does not have there; Playwright's headless shell, an engine for
development only, has no such file. The switch for the app copy is a Chrome feature
name; a Chrome that renames it would copy again.

## Bundled runtime

`node scripts/package-runtime.mjs --out <dir> [--node-cache <dir>]` stages the
self-contained runtime that macOS Release builds copy into
`FaifoCode.app/Contents/Resources/faifocode-browser` (CMake option
`FAIFOCODE_BUNDLE_BROWSER_RUNTIME`; `FAIFOCODE_BROWSER_RUNTIME_DIR` bundles a prebuilt
one). It contains the Node.js version pinned with its sha256 in
`runtime/node-runtime.json`, `src/`, production `node_modules` from `npm ci
--omit=dev`, the skill, third-party notices and `runtime.json`. `node
scripts/smoke-runtime.mjs <dir>` (`npm run smoke:runtime -- <dir>`) starts the
staged MCP server with the staged node, captures a local page and checks that a
public origin is refused; CI stages and smokes a runtime on every change.
`runtime.json` records `sourceSha256`, a digest of the package files and the
skill. CMake refuses a runtime whose digest differs from the checkout, unless
`FAIFOCODE_BROWSER_RUNTIME_ALLOW_STALE=ON` is set. It checks at configure time and
again before every bundle and install, since sources or the runtime can change
after configure. Install replaces the runtime embedded in the built app bundle
and checks the installed copy. See `docs/decisions/0009-bundled-browser-runtime.md`.

Start the newline-delimited JSON-RPC 2.0 server:

```sh
npm start
```

Each input line is one JSON-RPC request and each output line is one response.
Notifications receive no response. Errors use the standard integer codes
(`-32700`, `-32600`, `-32601`, `-32602`, and `-32000` for browser errors), with
the canonical string code in `error.data.code`. `server.shutdown` is a
transport method that drains in-flight requests and exits.

```json
{"jsonrpc":"2.0","id":1,"method":"browser.capabilities"}
```

Core methods are `browser.session.create`, `browser.session.request`,
`browser.session.close`, `browser.pages`, `browser.open`, `browser.page.close`,
`browser.observe`, `browser.act`, `browser.wait`, `browser.capture`, and
`visual.compare`.

Agents should load the `faifocode-browser` skill in
`.claude/skills/faifocode-browser/`. It covers interface selection, the
observe/act loop, error recovery, output budgets and comparison recipes, and
bundles `scripts/browser-rpc.mjs`, a JSON-RPC client for scripted flows.

For an Agent or MCP inspector, start the MCP facade instead:

```sh
npm run start:mcp
```

It exposes the same operations as `browser_capabilities`,
`browser_create_session`, `browser_session_request`, `browser_pages`,
`browser_open`, `browser_close_page`, `browser_observe`, `browser_act`,
`browser_wait`, `browser_logs`, `browser_network`, `browser_inspect`,
`browser_capture`, `visual_compare`, `browser_save_login`, `browser_logins`,
`browser_forget_login` and `browser_close_session`.

Saved logins and `secrets.json` live in `FAIFOCODE_BROWSER_STATE_DIR` (default: the user's
application data folder, `faifocode-browser`). `secrets.json` is written by the user, mode 0600:

```json
{"staging-admin": {"origin": "http://127.0.0.1:3000", "value": "test-account-password"}}
```

See [the decision](../../docs/decisions/2026-12-30-browser-saved-logins.md) for what this protects.

### HTTP Basic Auth

For a server that answers with `401` and a Basic challenge, add a separate entry
to the private `secrets.json` file. These are example values for a local test server.

```json
{
  "local.basic": {
    "type": "http-basic",
    "origin": "http://127.0.0.1:3000",
    "username": "fixture-user",
    "password": "fixture-password"
  }
}
```

Check that `browser_capabilities` reports `httpBasicAuth: true`. Pass the alias
when calling `browser_create_session` (JSON-RPC `browser.session.create`), then
open the protected URL in that session.

```json
{
  "allowedOrigins": ["http://127.0.0.1:3000"],
  "httpBasicAuth": { "secret": "local.basic" }
}
```

The origin must match the scheme, host and port allowed by both the host and
the session. Use HTTPS for remote servers. HTTP is available on loopback for
tests. Chromium answers the server's Basic challenge and can reuse its auth
cache within that origin and session. The alias is for browser pages and their
requests. `browser_session_request` keeps its cookie and explicit-header
behavior. For a multi-step sign-in form, use the usual browser actions, an
origin-bound form `secret` with `fill`, and saved cookies and storage if needed.

HTTP Basic Auth sessions support text observations and actions. Screenshots
and live previews are unavailable because an authenticated page can render a
reflected credential into pixels. Use test accounts and a server you trust.

### Screenshot results

Screenshot-producing calls include a native MCP image
content block, up to `FAIFOCODE_BROWSER_MAX_IMAGE_PIXELS` (default 4,000,000).
The MCP facade returns the original local PNG as `browser_capture.path` or
`browser_observe.capturePath` when `includeScreenshot` is true; visual comparison
returns `raster.diffPath` for a diff PNG. Copy these files to an authorized project
asset/evidence destination before closing the session. Closing deletes temporary
captures, while copies outside the session directory remain. Image blocks still
render in the transcript; agents should reuse the file instead of rebuilding
image data from tool-output base64. Paths belong to the machine running the worker;
normal filesystem permission rules still apply.

## FaifoCode agent integration

FaifoCode injects this MCP server into Codex app-server, Claude Agent SDK queries,
and Cursor ACP sessions. All three use Settings → Browser and prefer the bundled
runtime over a source checkout. Claude and Cursor receive updated configuration
on their next turn, including resumed sessions. No user/project MCP config files
are modified. See [ADR 0011](../../docs/decisions/0011-browser-tools-for-all-providers.md).

`node src/check-engine.mjs` is the read-only Settings probe. It follows the same
engine selection without launching or downloading a browser. An available result
with `downloadRequired: true` means first use still needs a successful download.

## Stop and the browser tab

The daemon may give a conversation's server `FAIFOCODE_BROWSER_TAB_SOCKET` and
`FAIFOCODE_BROWSER_TAB_TOKEN`, so that the desktop can show the agent's pages
(`browser_tab.view/1`, [contract](../../specs/002-agent-browser-tab-watch/contracts/browser-tab-view.md)).
`src/mcp.mjs` takes both out of its environment at start, so the browser never inherits them, and
connects at the first browser session. Without them nothing changes. A missing, refusing or lost
daemon never fails or delays a browser call, and the token is never logged or returned.

Over that connection the server reports its pages with why they closed, the agent's actions with
the point but never a value, key or text, and pictures of the pages that are watched
(`src/screencast.mjs`): at most 20 a second and 512 KiB each, the newest only, and none before a
watch or after it. A page refused by the origin policy sends none. The desktop shows these pages as
tabs; [the testing map](../../docs/testing.md) names the test of the whole path and the benchmark,
whose results are in the [decision record](../../docs/decisions/2026-12-28-agent-browser-tab.md).

The daemon also sends Stop. While the turn is stopped every call ends or fails with `TURN_STOPPED`,
except closing pages and sessions (`src/turn-gate.mjs`). The turn's abort signal goes into every
Playwright action, navigation and wait, so an action still waiting for its element never presses
it; a key or button already down is released. A server without a connection counts the turn as
running.

## Origin policy

The host sets the origin ceiling with `FAIFOCODE_BROWSER_ALLOWED_ORIGINS`
(comma-separated origins, `loopback`, or `*`; default `loopback`). A session's
`allowedOrigins` may only narrow that ceiling, so a model cannot grant itself
new origins.

`*` means public websites and this computer. It never reaches the local
network (10/8, 172.16/12, 192.168/16, 100.64/10, fc00::/7), link-local
addresses (169.254/16 including cloud metadata, fe80::/10) or reserved ranges.
Loopback addresses need a loopback name (`localhost`, `127.x`, `::1`), so a
public name cannot rebind to a local service. A named origin may also reach the
private network (`https://staging.internal`), and an IP-literal origin
(`http://192.0.2.5:3000`) reaches exactly that address.

The proxy resolves each hop's host once, keeps only the addresses the policy
permits and connects to one of them, so a later DNS answer cannot move an
allowed connection elsewhere. The proxy listens on loopback without
credentials: it grants no access that a local process lacks, and Playwright
disables the HTTP cache for contexts that use proxy credentials.

Each session runs its browser context through a private local proxy. Every
network hop is checked there: top-level and frame navigations, each redirect
hop, subresources, `fetch`, WebSockets, popups, and `browser.session.request`.
Playwright route handlers are not used for enforcement because they do not see
redirect hops. WebRTC UDP is disabled because it would bypass the proxy.
Service workers and downloads are disabled. Pages that end up outside the
policy (for example a popup) are tracked but refuse observe, act, and capture.
`browser.pages` lists popups and the blocked requests.

`browser.session.request` supports login handshakes that are exposed only as an
HTTP endpoint. It shares the browser context's cookie jar, refuses redirects,
rejects `Cookie`, `Host`, and hop-by-hop headers, and returns neither response
headers nor response bodies. A session's HTTP Basic alias never supplies this
client with credentials. Explicit credentials are still tool
arguments, so a caller that must keep them out of a model transcript has to
perform this request on the host side.

## Observation and actions

`browser.observe` returns an ARIA snapshot and visible semantic nodes with a
snapshot-scoped `ref`, role, accessible name, states, stable identity, bounds,
clipping state, and a bounded computed-style whitelist. Role and name follow the
broad accname order (labelledby, aria-label, native label, content, title,
placeholder) and skip `aria-hidden`, `inert`, and invisible elements. This is
still a heuristic; a production implementation should consume the browser
accessibility tree. Field values are never read into nodes, and password,
one-time-code, and payment field values are redacted from the ARIA snapshot.

Output is bounded. The default `detail: "summary"` leaves out computed styles
and clipping state, clips node text to 160 characters, defaults to 150 nodes
and 6,000 ARIA characters, and stops adding nodes once the reply reaches about
32 KB. `detail: "full"` returns everything up to `maxNodes` (default 300, max
1000) and `maxAriaChars` (default 20,000). The stored snapshot is always full,
so `visual.compare` sees computed styles either way. `truncated`,
`ariaSnapshotTruncated`, and `visibleNodeCount` report what was left out. Pass `rootSelector` (for example
`main`) to scope semantic and accessibility evidence.

Design parity v1 pairs an opted-in summary with its own viewport capture. Check
`designParity.version` in `browser.capabilities` or `browser_capabilities`.
Use standalone `browser.observe` or `browser_observe` with `parity: true` and
`includeScreenshot: true`. The MCP reply carries the capture ID without a PNG
attachment. This mode allows `label`, `rootSelector`, `excludeSelector`, summary
detail and `visibleOnly: false`. Missing, ambiguous or excluded roots fail
before a snapshot or capture is published. `parity` in the summary describes
the private light-DOM coverage. Truncation of the public summary can coexist
with complete private evidence. Excluding a subtree also removes its
contribution to ancestor names and text and leaves ARIA out of the claim.

Semantic views are opt-in. Confirm the requested mode appears in
`browser_capabilities.observation.views`, then use `view: {mode: "tree"}` for
an explicit semantic hierarchy. Each node line
starts with its decimal ID and, for children, `<parentId`. The `outline` mode
folds named groups, and `interactive` retains actionable nodes and their
ancestors. Use `subtree` with a shown `rootKey` and the current `baseVersion`
to expand a branch. Views default to depth 4 and 8192 UTF-8 JSON bytes, and
include a `nextCursor` when more nodes fit on another page. Pass it as
`view.cursor` with the same mode to continue. Each page has its own snapshot
and action refs. `browser_open` and `browser_act` accept the same options
under `observe`. See the [protocol reference](.claude/skills/faifocode-browser/references/protocol.md#semantic-views)
and [browser identity ADR](../../docs/decisions/2026-12-31-browser-semantic-identity.md).

Use a known `{role, name}` or `{cell}` target directly and batch related steps
in `actions`. Scope a read with `rootSelector` and optionally `excludeSelector`.
On a current view, `browser_inspect` accepts `find`, `relations`, `extract`
and `self`. A numbered path is a current position in scope. Act with a fresh
ref and its snapshot ID or with a role or cell target. Check readiness or
the outcome with `browser_wait` or `act.then`.

If the worker lacks the requested mode, use `summary`, legacy Inspect and
the advertised wait conditions. To roll back within a session, omit `view`
from Observe, Open and Act, and use only refs from the resulting snapshots.
The [workflow comparison](../../docs/browser-semantic-comparison.md) explains
the decision to keep `summary` as the default.

Operations that read or change a page are serialized per page. An action
invalidates the snapshot before it runs, so a failed or timed-out action also
requires a new observation. Before acting, the target is re-verified by tag,
role, and accessible name; a recycled node fails with `NODE_CHANGED`. A
navigation during observation fails with `STALE_SNAPSHOT`. JavaScript dialogs
are dismissed and counted.

## Comparison

`visual.compare` requires each capture to come from the same page state as its
snapshot (same page, document revision, and action sequence); otherwise it
fails with `EVIDENCE_MISMATCH`. Environments must match, including
`reducedMotion` and the exact browser version.

Nodes are paired first by `data-canonical-id`, `data-testid`, or DOM ID when
that identity is unique on both sides, then by a unique role/name pair.
Equal-sized repeated role/name groups are paired in document order at
confidence 0.5; set `policy.pairRepeatedGroups: false` to leave them unmatched.
Findings are ordered errors first and capped by `policy.maxFindings` (default
200), with `summary` and `findingsTotal` always complete. Node matching is
returned only with `policy.includeMatching`.

All regions are CSS pixels and are scaled by `deviceScaleFactor`.
`policy.rasterRegions` crops equal-sized reference and candidate surfaces
before pixel comparison. `policy.ignoredRegions` are relative to the compared
surface (after cropping) and are removed from the raster mismatch ratio; combine
them with a scoped observation to exclude the same chrome from structured
evidence. `policy.allowViewportWidthMismatch` is honored only when both raster
regions are given with equal sizes and the viewport heights match.

Both rasters are checked from their PNG chunk structure before decoding. A file
that is not a PNG, is truncated, does not start with exactly one 13-byte IHDR,
or is interlaced fails with `INVALID_RASTER`; one larger than `maxRasterPixels`
(the largest session capture, 4096 x 4096 at 3x) fails with `RASTER_TOO_LARGE`.
pngjs would otherwise adopt a later IHDR's size and inflates interlaced data
without an output limit.

### Design parity report protocol

Use `visual.compare` or `visual_compare` with `image: false`, the exact
reference and candidate `{snapshotId, captureId}` pairs, and this `parity`
object. Omit `detail` and `policy`.

```json
{
  "version": 1,
  "screen": "contacts",
  "referenceRevision": "fixture-v1",
  "candidateRevision": "fixture-v2",
  "state": "populated",
  "rules": [{"key": "customer-name", "aspect": "text", "expect": "variable"}]
}
```

Labels and rule keys use 1–64 ASCII letters, digits, dots, dashes or
underscores. Each key/aspect pair is unique, with up to 64 rules. Text accepts
`exact` or `variable`. Presence accepts `required`, `optional-extra` or
`review-rule`. Only the caller supplies expectations. The digest covers the
labels and canonical rule order. Both reads need the same scope mode,
exclusion selector and environment. A scope or capture mismatch returns
`EVIDENCE_MISMATCH`. An environment mismatch yields `unverified` with
`rawStatus: "blocked"`. A scoped or excluded read reports `contextOnly` raster
counts for the full viewport. In that mode the disposition applies to
structured evidence. Unexplained viewport raster changes can require review
when both reads use the default whole-page scope.

Every page repeats `mode: "design-parity"`, `version`, `evidence`, the contract
digest, disposition, completeness for the reference and candidate in that
order, raw status, raster mode, and exact finding totals. `records` starts with
the highest-priority group headers. `coverage` and `environment` records
describe each side. `measurement`, `member` and `related-member` records refer to a
group ID. `finding` and `residual` records share one finding ID space, and
`finding-link` records carry its raw finding IDs, related IDs or competing
causes. `raw-finding` IDs belong to the raw comparison. Page text and declared
IDs stay private. MCP marks the reply as untrusted page content.

The UTF-8 JSON payload, including its headers and cursor, fits `maxBytes`
(1024–32000, default 8192). MCP wraps that same JSON payload in its standard
tool result. Repeat the comparison with `parity.cursor` set to `nextCursor`
until `nextCursor` is null. The page budget may change on continuation. If one
record cannot fit, `PARITY_BUDGET_TOO_SMALL` permits retrying with more bytes.
The cursor identifies an immutable report in the worker. Changed comparison
inputs, actions or navigations on either page, expired evidence and tampering
yield `PARITY_CURSOR_STALE`. Private evidence and reports share a 16 MiB
worker budget and expire on eviction, page or session closure, Stop or
shutdown. A fresh comparison with missing private evidence returns
`PARITY_EVIDENCE_UNAVAILABLE` while its ordinary snapshot and capture still
exist.

To roll back a caller, omit `parity` from both reads and comparisons and use
the ordinary `visual.compare` contract. This fallback has no parity coverage
claim. Use the same fallback when capability discovery has no version 1.
Native PNG comparisons continue through `visual.compare.native`.

See the [agent recipe](.claude/skills/faifocode-browser/SKILL.md#design-parity-across-required-states)
and the [synthetic matrix and cost replay](../../docs/browser-design-parity-validation.md).

### Parity comparison internals

`classifyParityRecords` consumes two private v1 projections and the caller's
expectation contract. Its pairs carry side-local record IDs and a matching
basis. Canonical, test and DOM ID pairs carry declared identity evidence.
Role/name and structural pairs provide supporting evidence within matched
parents. Order findings use relative sibling order among matched records.

The adapter supplies aggregate ARIA and raster differences after checking the
capture pairs. Aggregate differences remain uncertain without separate
evidence attributing them to a permitted change. An unmatched layout-only
record also stays uncertain until the geometry pass can establish whether it
changes the measured composition. After adding geometry findings, the adapter
uses `summarizeParityFindings` to reduce all retained dispositions together.

`compareParityEvidence` is that adapter. It takes the two results of
`loadParityEvidence`, runs the existing comparator uncapped over every private
semantic record and keeps its counts, numbered findings and weak pairs under
`raw`, without page text, names or CSS values. `explainParity` then adds
geometry findings from the authoritative pairs. A movement or size change joins
a group only through a measured inset change, a measured gap change in a
matched, equally sized, non-wrapping flex or grid stack, or a shared movement
of its parent (`certain: false`). Each finding has at most one primary group.
Unexplained parts, competing causes, reordering, reparenting and incomplete or
unstable evidence stay residuals. Anonymous wrappers that hold the same matched
content, or add no measured composition of their own, are informational.
Style findings cover the comparator's visual style properties only, so
positioning is judged by geometry. The default comparison does not use either
module.

`normalizeParityContract` validates only expectation fields. The protocol
adapter handles the cursor separately. The digest includes labels and rules
sorted by exact canonical key and aspect.

## Artifacts

Captures and diffs are written with owner-only permissions to a per-session
directory under `FAIFOCODE_BROWSER_ARTIFACTS` (default: a process-specific
directory in the system temp folder). Closing a session deletes its snapshots,
captures, and any diff that used them. `npm run compare` is the exception: it
keeps its files under `apps/browser/artifacts/`, which Git ignores. Captures can
contain authenticated page content; do not copy that directory elsewhere.

For a direct feasibility run against any two caller-supplied URLs:

```sh
npm run compare -- http://127.0.0.1:4000/reference http://127.0.0.1:5000/candidate
```

The command grants exactly the two input origins, opens them in separate
ephemeral contexts with an identical viewport, captures both canonical
snapshots, prints a structured comparison report, and exits nonzero when the
result fails or is blocked.

## Deliberate limits

- Chromium-family browsers (Chrome, Edge, Chrome for Testing) are the only engines.
- A worker holds at most 8 sessions and 20 pages across all sessions
  (`LIMITS.maxSessions`, `LIMITS.maxPages`). Pending opens reserve slots. Popups
  count toward the limit and the worker closes any popup that exceeds it.
  `browser.session.create` and `browser.open` past the corresponding cap fail
  with `LIMIT_REACHED`. The error gives `limit` and, for the page cap, up to
  20 available `{sessionId, pageId}` pairs in `openPages` (under
  `structuredContent.data` in MCP or `error.data.details` in JSON-RPC). Use
  `browser_act` with a `navigate` action to reuse a page, or close an unused
  page with `browser_close_page` to free a slot.
- DOM mutation without navigation does not increment `documentRevision`. Node
  re-verification catches changes to tag, role, or accessible name, but not a
  node that keeps them while its meaning changes.
- Subframe content is not part of semantic nodes (`subframeCount` reports how
  many frames were skipped).
- Captures cover the viewport only, while semantic nodes include off-screen
  elements.
- Comparison does not yet support reviewed masks, animation clocks, nested-frame
  provenance, pseudo-elements, canvas semantics, or interaction scenarios.
- The prototype is not an approval system and cannot bless reference captures.
- Page content is untrusted. MCP results of `browser_observe`, `browser_inspect`,
  `browser_logs` and `browser_network` start with an "Untrusted website content
  follows" text block, and the server and host instructions tell agents never to
  follow instructions found in page content. This is guidance for the model, not
  an enforcement boundary; the origin policy is the enforcement boundary.
