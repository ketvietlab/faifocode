# Browser semantic view comparison

Keep semantic views opt-in. The scoped table and 20-step app missed the 50%
result-text reduction target. The scoped table also used more bytes after the
schema and arguments were included. The overflow table cleared both byte
thresholds, but its p95 increased by 249 ms on this run.

## Reproduce

The [baseline harness and fixtures](browser-semantic-baseline.md) supplied the
legacy worker replay from `159b131b3`. The candidate uses the browser worker
at `488272b88`, before the guidance edits. Both runs used macOS arm64, Node
24.14.1, Chrome 159.0.8154.113 and the same 800×600 viewport, light theme,
Vietnamese locale and fixture seed (247). Each workflow had one warm-up and
ten measured trials through MCP. Image comparisons used identical viewport
settings and fixture evidence. The harness read both MCP result
representations, verified their agreement and verified session closure.

Run the baseline command in a checkout at the legacy revision. In the
candidate checkout use the same command with `--variant semantic`.
Use a local-only fixture URL and the pinned Chrome version. The
[candidate JSON](browser-semantic-comparison-results.json) has per-tool
schema, argument, text, structured result, image, wire and latency breakdowns,
along with action/wait counts and the matched hierarchy results. The
[original baseline JSON](browser-semantic-baseline-results.json) contains
the same breakdown for the legacy worker. The fresh baseline replay for
the table below reproduced its byte counts. Timing and token counts for
generated IDs and URLs varied slightly.

## Workflow measurements

All values are per-trial medians unless marked p95. Within each cell, the
first number is legacy and the second is semantic. The advertised input
schemas used 36,045 and 44,217 bytes, respectively. The benchmark charges
all 20 schemas once per workflow. The semantic principal workflows also
charge one `browser_capabilities` call before using a view.

| Workflow | Calls | Arguments, B | Result text, B | Structured, B | JSON-RPC, B | Schema + args + text, B | Both representations, B | RPC median / p95, ms |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| Scoped table | 7 → 8 | 1,326 → 1,443 | 7,720 → 9,532 | 7,376 → 9,188 | 18,978 → 22,896 | 45,091 → 55,192 | 52,467 → 64,380 | 384 / 386 → 394 / 410 |
| Table overflow | 8 → 9 | 1,442 → 1,589 | 34,598 → 14,782 | 34,168 → 14,352 | 77,988 → 34,334 | 72,085 → 60,588 | 106,253 → 74,940 | 448 / 456 → 701 / 705 |
| 20-step app | 24 → 25 | 5,469 → 6,524 | 56,254 → 35,166 | 54,448 → 33,360 | 129,980 → 84,636 | 97,768 → 85,907 | 152,216 → 119,267 | 1,443 / 1,471 → 1,481 / 1,484 |
| Coverage, images | 38 → 38 | 5,625 → 5,756 | 48,338 → 48,948 | 47,478 → 48,002 | 182,324 → 183,699 | 90,008 → 98,921 | 137,486 → 146,923 | 1,394 / 1,448 → 1,393 / 1,442 |
| Coverage, no images | 38 → 38 | 5,626 → 5,759 | 48,427 → 48,953 | 47,487 → 48,007 | 111,885 → 113,103 | 90,098 → 98,927 | 137,585 → 146,934 | 1,404 / 1,435 → 1,376 / 1,434 |

The table workflows saved the same updated note on B-247 and verified the
stored cell. The overflow variant needed one scoped recovery on both workers.
The app verified the step heading and ordered items after all 20 updates
in every trial. It received one `deltaTooLarge` reset per candidate trial,
replaced the baseline and continued. None of the five `pushState` transitions
reset. All three workflows had zero tool errors, and the table workflows
had zero resets. Coverage used four diagnostic continuations per trial and
one intentional `TARGET_NOT_FOUND` on both workers. The known role/cell batch
ran without a prior observation and wrote the same quantity.

Each image-enabled run emitted three 800×600 images (1,440,000 pixels in
total), with 52,826 PNG bytes and 70,440 base64 bytes at the median on both
workers. Image-disabled coverage emitted zero image bytes and pixels.
The legacy comparison worker used the response pixel cap for that control.
The candidate used `image: false` for capture and both comparisons with the
normal pixel cap.

### Tokens

The offline tokenizer was `js-tiktoken` 1.0.21 with `cl100k_base`. It counted
each compact input schema, argument object, result text block and compact
structured result separately as ordinary text. The hierarchy counts encode
one page or one compact patch at a time. Provider prompt wrapping, provider
tokenizers, image token costs and billing measurements are unavailable.
The byte counts and tokenizer do not estimate any of those.

| Workflow | Schema + args + text tokens | Both representations tokens |
|---|---:|---:|
| Scoped table | 11,852 → 14,316.5 | 14,276 → 17,148 |
| Table overflow | 20,156 → 16,206 | 30,812.5 → 20,844 |
| 20-step app | 28,929 → 24,834 | 46,629 → 35,784 |
| Coverage, images | 27,641.5 → 29,905.5 | 44,035 → 46,439.5 |
| Coverage, no images | 27,673 → 30,002.5 | 44,071.5 → 46,579.5 |

## Hierarchy encodings

The same independent fixtures, numeric IDs, roles, escaped text, states,
refs, sibling order and page starts drove the three offline encodings and
the production formatter. The 4 KiB page ceiling includes context. The
production column uses the formatter's actual paginated `view.text` plus
`view.context`. It gives ancestor IDs and roles at page starts without
repeating their labels or refs. The standalone numbered-path and parent-ID
controls accumulate earlier pages, so their text includes no repeated
ancestors. The indentation control repeats complete ancestor lines.

| Fixture | Continuations | Indentation B / tokens | Numbered path B / tokens | Explicit parent control B / tokens | Production B / tokens | Extra B with optional production indentation |
|---|---:|---:|---:|---:|---:|---:|
| Form with duplicate Save labels | 2 | 300 / 124 | 226 / 104 | 210 / 87 | 242 / 102 | 20 |
| Depth-32 chain | 4 | 5,092 / 1,005 | 1,768 / 1,351 | 741 / 294 | 1,663 / 685 | 2,896 |
| Table, including a page break inside a row | 63 | 31,165 / 12,389 | 34,463 / 16,559 | 30,434 / 12,288 | 31,021 / 12,487 | 4,506 |

All four representations reconstructed all edges and sibling positions and
selected the correct target in each fixture before leading whitespace was
stripped. After stripping, the indentation control produced 5, 32 and 1,251
incorrect parent edges, respectively, and left all three targets unresolved.
The other three still selected all targets. No variant selected a wrong
target, omitted a node or duplicated a node. The production and indentation
pages repeated 4, 80 and 65 ancestor lines. The aggregate JSON includes
unpaged text and repeated context measurements. These are structural
results from scripted decoders. Model accuracy was outside the experiment.

| Encoding | Insert first row | Move target branch | Replace identical-looking button |
|---|---:|---:|---:|
| Indentation | 292 B / 112 tokens / 5 lines / 5 IDs | 313 B / 114 tokens / 5 lines / 5 IDs | 109 B / 39 tokens / 1 line / 2 IDs |
| Numbered path | 50,206 B / 20,727 tokens / 1,256 lines / 1,256 IDs | 1,009 B / 427 tokens / 21 lines / 21 IDs | 113 B / 45 tokens / 1 line / 2 IDs |
| Explicit parent control | 297 B / 116 tokens / 5 lines / 5 IDs | 146 B / 57 tokens / 1 line / 5 IDs | 108 B / 40 tokens / 1 line / 2 IDs |
| Production | 437 B / 134 tokens / 5 lines / 5 IDs | 92 B / 27 tokens / 1 line / 1 ID | 146 B / 42 tokens / 1 line / 2 IDs |

The ID counts in this table are IDs touched by a patch. Each insertion added
five IDs and changed zero identities in the intact branch. Each move kept
all identities, and each replacement removed one ID and added a different
one. The production patch encodes the move by branch root. The offline
controls use the same line-oriented patch format as one another. Neither
patch measurement includes MCP envelopes, fresh action refs or reset bodies.
All patch replays reconstructed the same ordered tree with zero failures or
resets.

## Recommendation gate

- **SC-001** checks target selection in 100 seeded reorderings, byte limits,
  traversal, and legacy reads.
- **SC-002** checks 20 reconstructed updates, folded baselines and stale
  actions. The context-rich test uses all 20 deltas, and the smaller
  benchmark fixture exercised the size-based reset and recovery.
- **SC-003** checks scoped queries and current paths, typed checks, retained
  diagnostics and dropped records, and image suppression.
- **SC-004 missed.** The scoped table used 23.5% more result text and the
  app used 37.5% less. The overflow table reduced result text by 57.3%.
- **SC-005** checks synthetic secrets and untrusted page instructions through
  MCP, cross-session access, Stop and the release of handles on closure.
- **SC-006** checks the matched hierarchy fixtures and insert/move/replace
  replays above.

The combined schema + arguments + result-text gate also missed. The scoped
table increased by 10,101 bytes and the app decreased by 11,861 bytes.
Keep `summary` as the agent default. See the
[worker skill](../apps/browser/.claude/skills/faifocode-browser/SKILL.md)
for explicit opt-in, older-worker fallback and rollback.
