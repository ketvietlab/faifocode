# Browser design parity validation

The replay uses the synthetic Contacts fixture and the [approved verification plan](../specs/005-browser-design-parity/plan.md#verification-and-rollout). The results below were measured against Browser MCP v1 at `1e1e1d0f2c90` on macOS arm64, Node 24.14.1 and Playwright 1.63.0 Chromium headless shell revision 1243 (`153.0.8010.12`). The fixture serves both revisions over loopback. The browser uses scale 1, `en-US` and reduced motion.

## Results

- **SC-001 passed.** The inset and gap produced one measured group each. Both groups matched their authored cause, for a precision of 2/2 on these fixtures. The 12 px top inset explained seven raw geometry findings. Increasing the row gap from 8 to 12 px explained six raw geometry findings. The independent color finding remained as the only gap residual. The inset, gap and missing-ID calibrations had zero unexplained raster residuals. The transparent wrapper and boxless variant tests also passed.
- **SC-002 passed.** Across 100 seeded permutations, stable inputs and adversarial missing or duplicate keys produced zero incorrect confident matches. In the rendered missing-ID control, the observations changed zero pixels and parity retained 24 residual records with an `uncertain` disposition. The expectation tests kept unrelated changes visible. In the matrix's changed-data cell, an explicit `text: variable` rule made the affected text finding `expected`. The independent ARIA change still required review.
- **SC-003 passed.** The required matrix contains 13 cells. Twelve executed with complete coverage. All four 800×600 baseline cells passed and all four 390×844 baseline cells found overflow across the light, dark, populated and restricted combinations. Overflow was detected at 479 px and cleared at 480 px. Each of the five failing cells had seven raw geometry findings and 13 structured clipping findings. The extra 390×844 long-label cell matched and the changed-data cell was uncertain. The missing dark restricted cell remained skipped and unverified. There were zero false matches and zero missed overflows in these checks. Missing capture, partial collection, invalid substituted capture and stale continuation checks prevented unsupported matches. Reconciliation rejects duplicate keys and environment mismatches. A replay containing only matches plus the skipped cell is still unverified. The full matrix disposition is mismatch, with the missing and uncertain cells still listed.
- **SC-004 passed.** At 1,024 bytes, both JSON-RPC and MCP reconstructed the complete report in order, with identical totals and no omitted or duplicate records. Tests also covered escaped and multibyte content, cursor tampering, eviction and both session close orders. Legacy browser and raster-only native controls retained their contracts. The default observation made one DOM collection with zero extra collection, captures or parity evidence writes. Requesting a legacy screenshot added exactly one capture and no extra walk. The synthetic reports omitted fixture labels, secret values and capture paths. Closing the matrix sessions removed the captures and reduced retained parity evidence to zero.

The matrix runner joins each measured cell to the exact screen, fixture, reference and candidate revisions, state, viewport, theme, locale, scale and reduced-motion key. It verifies both observed environments and the returned evidence pairs. It keeps those IDs in the running test and emits only aggregate dispositions and clipping counts. Historical observation pairs can still describe their earlier state. After a page changes, use new evidence for a claim about its current state.

## MCP cost

Each sample covers the gap and overflow pairs at the same viewport in light, populated state. Each mode ran ten times per viewport after a warm-up, in rotating order. The measurements sum four Observe calls and two Compare calls plus all parity continuations at 2,048 bytes. Setup, Wait and cleanup time are outside those totals. Wire bytes count the newline-delimited MCP replies including any image attachments. Text bytes count the decoded text blocks, including the untrusted-content notices. Structured bytes count encoded payloads. PNG bytes count the decoded attachments. The table shows medians except in the p95 column. No tokenizer was used.

| Viewport | Mode | Wire bytes | Text bytes | Structured bytes | Compare pages | Compare payload bytes | Median ms | p95 ms |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 800×600 | Legacy summary | 70,384 | 11,663 | 11,147 | 2 | 1,481 | 322.2 | 363.2 |
| 800×600 | Legacy full | 95,218 | 23,100 | 22,584 | 2 | 2,562 | 308.3 | 367.7 |
| 800×600 | Parity | 42,493 | 19,568 | 18,794 | 5 | 8,520 | 277.1 | 294.6 |
| 390×844 | Legacy summary | 69,089 | 11,710 | 11,194 | 2 | 1,528 | 282.8 | 310.1 |
| 390×844 | Legacy full | 98,291 | 25,170 | 24,654 | 2 | 4,639 | 278.0 | 311.5 |
| 390×844 | Parity | 62,651 | 28,866 | 27,662 | 10 | 17,388 | 281.1 | 316.0 |

The paired parity latency delta versus legacy summary was −45.5 ms median and +13.9 ms p95 at 800×600, and +4.4 ms median and +33.3 ms p95 at 390×844. Versus legacy full it was −29.6 ms and +2.7 ms at 800×600, and −4.2 ms and +42.0 ms at 390×844. Each mode reported seven raw findings per desktop suite and 21 per mobile suite. Legacy Observe attached 33,659 decoded PNG bytes per desktop suite and 32,615 per mobile suite. Parity Observe attached zero bytes. The matrix replay in the same worker implementation peaked at 31,781 retained parity bytes for private evidence and paged reports, measured separately from MCP timings. That peak excludes browser memory and files on disk. The worker's shared evidence limit is 16 MiB.

These costs apply to small synthetic screens on the pinned renderer. Image delivery accounts for much of the wire difference. Complete parity reports can cost more text and calls than legacy summaries, especially when clipping produces many findings. The replay covers the declared fixtures, not arbitrary sites, fonts, permissions or engines. It supports continued opt-in use for comparable states. Release or design approval still requires a reviewed reference and evidence for every required state.

## Reproduce locally

From `apps/browser`, run `npm ci` and `npm run install:browser -- --only-shell`. If you set `PLAYWRIGHT_BROWSERS_PATH`, keep it identical for install and replay. Use the project's browser harness and avoid running other browser tests during the timing sample.

```sh
export FAIFOCODE_BROWSER_ENGINE=playwright FAIFOCODE_BROWSER_DOWNLOAD=0 FAIFOCODE_BROWSER_WINDOW=0
node --test --test-concurrency=1 \
  test/parity-matrix.test.mjs test/parity-fixtures.test.mjs test/parity-matching.test.mjs \
  test/parity-classification.test.mjs test/parity-collection.test.mjs test/parity-grouping.test.mjs \
  test/parity-report.test.mjs test/parity-transport.test.mjs test/parity-legacy.test.mjs \
  test/browser-service.test.mjs test/comparator-limits.test.mjs
FAIFOCODE_PARITY_BENCHMARK=1 node --test test/parity-benchmark.test.mjs
```
