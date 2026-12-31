# Browser semantic baseline

This benchmark captures the legacy browser.v0 MCP worker at the approved baseline
of [feature 004](../specs/004-browser-semantic-tree/plan.md). The synthetic
[site](../apps/browser/test/fixtures/semantic-baseline/site.mjs) and
[ordered-edge fixtures](../apps/browser/test/fixtures/semantic-baseline/hierarchy.mjs)
are reusable for the follow-up comparison. Every browser request goes to a
dedicated loopback server. The worker uses its normal MCP stdio entry point, a
temporary profile and a fresh state and artifacts directory. The harness
preserves only aggregate numbers. It uses no provider calls.

## Reproduce the run

Install the locked browser development dependencies, then point the harness at a
locally available Chromium. The committed run uses installed Chrome with the
version in the command below. The harness checks that version on every session
and disables browser downloads. You can also prepare the repository's pinned
Playwright Chromium with `npm run install:browser` and select `--engine
playwright` with its exact version when running a new baseline.

```sh
cd apps/browser
npm ci
# Choose an existing scratch directory. Install the optional offline tokenizer there.
npm install --prefix "$SCRATCH/browser-tokenizer" --no-save js-tiktoken@1.0.21
node scripts/semantic-baseline.mjs \
  --scratch "$SCRATCH" \
  --engine chrome --chromium-version 159.0.8154.113 \
  --trials 10 --tokenizer-prefix "$SCRATCH/browser-tokenizer" > "$SCRATCH/browser-baseline.json"
node --test test/semantic-baseline.test.mjs test/mcp.test.mjs
```

The harness runs one untimed warm-up per workflow. Each measured trial creates and
closes a context. By default, each workflow runs ten trials. Use `--workflow`
for a single workflow and `--trials 1` for a smoke check. Omitting the tokenizer
prefix yields `null` token counts.

## Workflows

- **Table scoped.** Find B-247 in a known tail band of 10 rows, open its dialog,
  fill and save in a single Act batch, wait for the confirmation in that call,
  and independently inspect the stored cell. The 250 rows have a key, one of
  three repeated names, a note and an edit button. The note contains Vietnamese
  text and emoji.
- **Table overflow.** Start the same task with the default whole-page summary.
  Assert truncation and absence of the target, recover with a scoped Observe,
  and complete the same edit and verification.
- **20-step app.** Reuse the previous Open or Act observation to act on the
  next button. Assert the visible step and ordered items after every update,
  including five insertions, five deletions, five reorders and five
  `pushState` navigations.
- **Coverage with and without images.** Exercise all 20 tools, 11 actions and
  four standalone waits across the workflows. Coverage includes a known-role
  and known-cell batch before any Observe on that page, an intentional
  target-missing error, named synthetic login metadata, a virtual list, log
  and network defaults and filtered pagination. Visual Compare compares the
  same fixture evidence with itself. Native Compare uses an opaque black
  synthetic PNG at the same viewport and scale. The images-off trial uses
  `image: false` for Capture and a one-pixel worker response cap for the two
  comparisons. The comparisons still generate their diffs, and the cap adds
  an omission text block to each response.

Each run fixes an 800×600 viewport, device scale 1, light theme, Vietnamese
locale, reduced motion and fixture seed 247. Session cleanup is part of the
count. The runner also attempts cleanup when a workflow assertion fails.

## Accounting

- The worker's advertised `inputSchema` is serialized as compact JSON once
  per tool for the schema baseline, including all 20 advertised tools for
  each workflow. The Tools List request and response sizes are recorded once
  in `discovery`; they include metadata and framing. Initialization is
  excluded from workflow traffic.
- Argument bytes are the UTF-8 size of the compact MCP arguments object per
  call. Result text bytes sum the UTF-8 size of every `content` text block,
  including the trust marker, image omission messages and errors. Structured
  bytes are the compact JSON size of `structuredContent` per call.
- The text-only script reads the JSON text block. The dual-representation
  script also retains the serialized structured result, and every call
  verifies the decoded values agree. The two totals add schemas and arguments
  once to each trial, then add each retained result representation. Image
  bytes are tracked separately from text: count, PNG bytes, base64 bytes and
  width × height summed across emitted images. The JSON-RPC total sums the
  SDK's compact requests and responses with their newline terminators and
  includes both representations and images.
- Tokens use local `js-tiktoken` 1.0.21 with `cl100k_base`. Encode each
  compact input schema, argument object, text block and structured result
  separately as ordinary text, then sum the counts. Hierarchy text is
  encoded per page (or once as unpaged text), and each ordered patch is
  encoded as compact JSON. Token totals cover these exact strings and exclude
  image data, transport framing and a provider's prompting or billing.
- Latency is measured at the SDK transport, from dispatch to arrival of the
  parsed reply. Trial latency sums every MCP call, including cleanup and
  fallback, while excluding tokenizer and assertion time. The report uses the
  median and nearest-rank p95. `workflows.*.totals` summarizes individual
  trials. `byTool` totals bytes and counts across all trials and uses a
  per-call latency distribution. `resets` counts stale-snapshot replies or a
  failed nested observation; the explicit stale/missing-target paths differ,
  and the intentional missing target counts only as an error.

## Hierarchy controls

The fixture defines ordered edges, exact target IDs, page starts and expected
states after edits. The three encodings share the node data, labels, sibling
order and page starts, with a common 4 KiB ceiling. These fixed pages test
continuation without differences in page packing. The 32-level chain spans
pages and the 250-row table splits inside rows. Indentation repeats ancestors
at the start of a page and clears the decoder stack on each page. Numbered
paths use the prefixes collected on prior pages. Explicit parent IDs recover
the edges directly. Paged byte counts include repeated ancestor lines and
newline delimiters. Continuation counts exclude the first page.

For each encoding, the script reconstructs ordered edges and chooses a target by
its parent ID, role and label. It repeats the check after trimming leading
whitespace. It replays the same insert, branch move and identical-looking
replacement against prior rows with a common synthetic patch format. The patch
lists dropped IDs, placements relative to the preceding ID and changed rendered
lines. Retaining a longest common subsequence of surviving IDs minimizes the
number of placements. Byte and token counts include the full patch. Patch
replays are checked against the independently declared edges and target; a failed reconstruction
would require a reset. These checks measure scripted recoverability and encode
no assumptions about model selection accuracy.

## Recorded results

The [aggregate JSON](browser-semantic-baseline-results.json) contains ten trials
per workflow on macOS arm64 with Node 24.14.1 and Chrome 159.0.8154.113. The
advertised input schemas occupy 36,045 UTF-8 bytes in total. The table below
shows per-trial medians except for the last column.

| Workflow | Calls | Result text bytes | Structured bytes | RPC bytes | Text-only bytes | Dual bytes | Text-only tokens | Dual tokens | RPC median / p95 (ms) |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| Table scoped | 7 | 7,720 | 7,376 | 18,978 | 45,091 | 52,467 | 11,830 | 14,239 | 395 / 406 |
| Table overflow | 8 | 34,598 | 34,168 | 77,988 | 72,085 | 106,253 | 20,131 | 30,772 | 465 / 473 |
| 20-step app | 24 | 56,254 | 54,448 | 129,980 | 97,768 | 152,216 | 28,897 | 46,575.5 | 1,458 / 1,485 |
| Coverage with images | 38 | 48,338 | 47,478 | 182,324 | 90,008 | 137,486 | 27,605 | 43,981 | 1,384 / 1,416 |
| Coverage without images | 38 | 48,427 | 47,487 | 111,885 | 90,098 | 137,585 | 27,711.5 | 44,126 | 1,397 / 1,498 |

The scoped table, overflow table and app finished with zero errors and resets.
Overflow needed one recovery call. Each coverage trial exercised four
diagnostic continuation calls and one intentional target-missing error. The
image-enabled coverage emitted three 800×600 images, adding 52,826 PNG bytes
and 70,440 base64 bytes per trial at the median. The image-disabled coverage
emitted zero images.

All three controls reconstructed the original edges and sibling order and
selected every target on the unmodified pages. After trimming leading spaces,
the indentation decoder could not resolve any of the three targets. The
numbered-path and explicit-parent controls still resolved all three. Each
250-row tree needed 63 continuation calls at the fixed page starts.
The unpaged indentation payload was 39,451 bytes. Its 65 repeated ancestor
lines raised the paged total to 41,263 bytes.

| Encoding | Paged table bytes | Paged table tokens | Insert delta bytes / lines rewritten | Move delta bytes / lines rewritten | Replace delta bytes / lines rewritten |
|---|---:|---:|---:|---:|---:|
| Indentation | 41,263 | 15,796 | 304 / 5 | 363 / 5 | 144 / 1 |
| Numbered path | 43,917 | 19,771 | 62,939 / 1,256 | 1,215 / 21 | 148 / 1 |
| Explicit parent | 41,025 | 16,269 | 304 / 5 | 161 / 1 | 143 / 1 |

All nine patch replays reconstructed the expected tree and target without a
reset. Moving the row emitted five placements in each encoding. The ordinal
changes in numbered paths required rewriting 21 lines. The deep chain needed
5,963 paged bytes in indentation, 2,025 in numbered paths and 1,023 in
explicit parents. Numbered paths rewrote all
affected descendant positions after insertion before the first row.
