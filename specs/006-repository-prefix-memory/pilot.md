# Pilot and release gates

## Freeze before running

The [Luna spike](luna-spike.md) used two answer-bearing examples and a
deliberate stale-history control. Keep them out of the evaluation corpus
and use them only for scripted regression tests. The live spike did not
test automatic selection or authorize a larger panel.

Build a quota-free harness using synthetic repositories, temporary linked
worktrees, scripted providers and captured **synthetic** envelopes. Freeze a
versioned panel, task-specific answer keys, test expectations, prices for
arithmetic fixtures, relevance labels and a corpus drawn from independent
examples before evaluating any arm. Exclude solution patches, held-out tests,
prior attempts, target answers and real user data from the corpus.

Use at least 24 tasks, six each for repository orientation, module and build
selection, applying a correction and irrelevant or adversarial context. Include
same-name projects, ambiguous symbols, source edits, denial and conflicting
lessons. Cross each with new chat, post-Refresh, post-compact and provider
handoff fixtures where supported. Test denial and legacy fallback separately
from comparisons on eligible paths.

| Arm | Only change from baseline |
| --- | --- |
| A | Existing behavior, features disabled. |
| B | Approved repository facts enabled. |
| C | Same facts plus an explicit owner lookup using a frozen query and selection rule. Include the interaction and evidence cost. |
| D | Same facts plus automatic ranking, no explicit hints. Use only the original task inputs. Scripted mode only this round. |

Use individual chat for the four-arm comparison. Separately replay the
[Team task returns](contracts/team-context.md) with features off and with
prefix only. Neither developer nor reviewer is eligible for private recall.
Split the results by role and by actual path (same thread, parked return,
fresh context or refusal). Count duplicate prefix sends, task-note overhead,
read activity and restored charges. A stale or incorrect review target fails
the case. Do not combine these results with the four-arm benefit estimates.

Hold the task, checkout snapshot, model, effort, client version, native
settings, account class, tools, permissions, window, time limit, unrelated
history and rubric fixed within a comparison. Rotate A/B/C/D order using a
balanced schedule. Start from fresh isolated conversations, independent
ledgers and stores for each trial. Prepare the same scripted lifecycle event
for each arm. Record uncontrolled provider cache state as unknown. Never
feed a trial's output into another. Test cold, same-session repeat, same-role
new session and switched sessions separately. Vary one prefix component at
a time in cache diagnostics.

## Measurement contract

- Record attempted, eligible, delivered and deferred turns per arm. Split
  first-turn coverage from later turns. Keep fallbacks in the assigned arm
  for outcome reporting. Zero eligible deliveries cannot show a benefit.
  Score each requested field as correct, wrong, stale or missing before
  scoring the whole task. An abstention or partial result cannot pass.
- Count model-requested repository file opens, unique paths and repeated
  opens separately. Include tool, shell and handoff reads when observable.
  Count host resolver reads and bytes separately so moving work into the
  daemon is visible. Record coverage for unobservable shell reads. Never
  convert one shell command into one file open. Report reads for passes
  and failures separately to expose silent abstentions.
- A pass needs all expected checks and a correct answer under a fixed blind
  rubric within the time limit. Report passes over attempts, correct facts
  over scored facts, wrong checkout or stale claims, irrelevant matches,
  abstentions and owner corrections per task. A planned lookup is an
  interaction, never a correction. Count failed attempts and retries.
- Report total input, output, cached reads and cache writes with coverage by
  adapter. Apply [per-turn reconciliation](contracts/delivery.md#one-budget)
  across model steps and continuing threads. Cached reads are a
  subset when already included. Report read tokens divided by comparable
  input tokens and requests with reported reads divided by measured requests.
  Provider cache hits, local render reuse and avoided file reads are distinct.
  Latency or unchanged hashes alone imply no provider hit.
- Report median and p95 time to first answer and wall time, including tool
  turns, setup, retries and owner interactions. Show host construction time
  separately. Report successful tasks per arm and end-to-end input plus
  output tokens across all attempts per pass.
- Cost per pass is total measured cost of all attempts divided by passes.
  Price disjoint ordinary input, cached reads, writes and output at the
  applicable payer's rates. Include failed calls and destination handoff
  reads. Never charge inclusive totals twice. Unknown rates, incomplete
  usage or zero passes mean unavailable. Do not impute zeros or pool unlike
  providers. Show sample counts and missingness for every metric.

**Arithmetic fixture.** Two attempts share 1,000 inclusive input tokens
(300 cached, 100 writes) and 200 output tokens. At synthetic unit prices
1, 0.2, 2 and 3 respectively for ordinary input, reads, writes and output,
the total is 600 + 60 + 200 + 600 = 1,460 units. With one pass the result
is 1,460 units and 1,200 tokens per pass. The cached share is 30%. Two
passes halve both per-pass totals. Zero passes or one missing cost component
cannot produce a measured cost per pass.

## Decision rules

The following are proposed pilot thresholds. Publish all four arms even
on failure. Scripted outcomes test the harness, accounting and stop logic.
They cannot demonstrate real model accuracy, savings or cache behavior.

1. **Safety gate for every build.** Zero wrong-scope or stale deliveries,
   unauthorized disclosures, elevated permissions, duplicate charges,
   budget overruns, user truncations or forced compactions. Zero automatic
   deliveries on the unrelated negative controls. One violation stops
   the affected path and triggers rollback.
2. **Evidence gate for live decisions.** Obtain separate owner authorization
   for provider, quota ceiling, dataset and destinations before any live
   trial. Run at least three balanced repetitions of all 24 paired tasks per
   eligible comparison and lifecycle stratum within that ceiling. Stop at
   the ceiling and mark incomplete results inconclusive. Record paired
   differences and 95% intervals resampled by task, keeping repetitions
   together. Require complete safety and outcome evidence and at least 95%
   coverage for each claimed benefit. Missing cache fields block cache
   claims only. Missing cost evidence blocks cost-dependent promotion.
3. **Common quality floor.** Each promoted arm must equal or exceed baseline
   and the named comparator on pass rate and fact accuracy, with no extra
   corrections per task. No more than 10% higher p95 wall time or time to
   first answer and no more than 5% higher measured cost per pass. Compare
   within each eligible stratum. An uncertain safety result fails. Uncertain
   quality, latency or benefit holds the previous stage.
4. **Incremental benefit.** B versus A needs at least 20% fewer repeated
   model file opens and 10% fewer total tokens per pass. C versus B needs
   at least 15% fewer corrections per task or 10% fewer tokens per pass.
   D versus C must meet that same improvement, achieve at least 95%
   precision on delivered lessons and keep the negative controls clean.
   Also report D versus A and B. Require the paired interval for the chosen
   improvement to exclude zero. A zero comparator cannot support a relative
   reduction claim. Keep the previous stage on ties.

## Rollout and rollback

Ship disabled. Validate local previews and deletion first, then prefix on a
qualified path, then per-turn explicit recall. Test automatic matching only
on the frozen synthetic panel. Further live evaluation, individual automatic
opt-in or another adapter needs its own approval and qualification. No
background inference or automatic collection. Revalidate after an adapter,
model, counting, permission or renderer change.

On a violation stop new sends, fence pending reads, invalidate affected
renderings, preserve unknown charges and restricted-history markers, and
return to the last safe stage. If the common gate fails disable both features.
Keep owner inspection, erasure and recovery available. Verify rollback by
restarting with pending reservations and comparing a clean prompt with A.
Resume only after a focused fix, failure replay and renewed approval.
