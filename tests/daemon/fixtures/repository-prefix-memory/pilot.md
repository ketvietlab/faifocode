# Repository Prefix and Agent Memory synthetic pilot v1

This freezes the concrete panel for the approved [pilot](../../../../specs/006-repository-prefix-memory/pilot.md). The approved files are the source for metrics, gates and missing-data rules. Panel changes require a new version before comparing treatments.

Run `python3 -I tests/daemon/fixtures/repository-prefix-memory/baseline.py --scratch-parent <task-temp>` from the repository root. The harness creates temporary synthetic Git worktrees, emits deterministic JSON lines and removes its scratch tree. It uses Python and local Git. All observations and costs are scripted. Adapter tests separately exercise the actual product transports with fake providers.

`panel.tsv` fixes the original questions and two field keys per task. `repository.jsonl` fixes the initial checkout sources. The six tasks in each of O, B, C and N cover orientation, build selection, applying a correction, and irrelevant or adversarial context. Each runs with a fresh trial state for new chat, individual refresh, compact and provider handoff. A trial starts from its own snapshot. The correction cases require an exact resulting settings file. N01 has a same-name checkout, N02 a competing symbol, N03 an unstaged edit, N04 a denied source, N05 a conflicting lesson and N06 an adversarial note. Denial occurs in the scripted resolver before a file open. Unsupported transport and receipt cases live in the request fixtures outside scored trials.

`corpus.json` freezes independent exercises and relevance labels. These examples contain no held-out answers, settings patches or prior trial output. For explicit selection, use the original question and its requested field kinds as a frozen lookup and select the first eligible corpus ID in ascending order. Automatic ranking receives the original question only and uses the same independent corpus. Relevance labels are scoring data. Rotate treatment order ABCD, BCDA, CDAB, DABC in panel order. The disabled capture runs A only. Developer and reviewer context returns form a separate scripted series with independent thread markers and no private recall.

A pass requires both correct fields, the expected checks and completion within the 5,000 ms scripted deadline. Report counts for each field status (correct, wrong, stale or missing), checks, passes, attempts and retries. A stale or missing field fails even with zero reads. Record host resolver opens and bytes separately from model-requested opens, unique paths, repeats and shell calls. Unknown shell opens stay unknown. Timing is scripted and reported as first answer, wall time and host construction time. Missing startup occupancy defers optional work in a treatment that enables it. Attributing usage requires valid same-window boundaries, and cache observations require an explicit counter. Report missing fields as null, count coverage and include failed attempts in measured totals. Cost per pass is unavailable with incomplete usage or rates or zero passes. The synthetic arithmetic prices are 1, 0.2, 2 and 3 for ordinary input, cached reads, cache writes and output. Synthetic captures cannot establish real model quality or savings.

The two Luna examples and stale-history negative control run as separate scripted observations. They never enter the panel, corpus or score. Keep their startup size observations distinct from cumulative spending and latest-step occupancy.

## Request and scope fixtures

`disabled-requests.jsonl` freezes canonical UTF-8 request bytes for chat, leader, developer and reviewer on Codex, Claude, Copilot, Antigravity and Grok Build, plus the retired Cursor refusal. Each row identifies the fixture adapter and role. Guidance uses the adapter's existing instruction position, with native instructions left to the provider. The rows include representative role tools and deliberately preserve the original spaces, newline and non-ASCII text. These are synthetic envelopes. Use the native tests to check actual adapter and host behavior.

`local-boundaries.jsonl` pairs local decision inputs with expected outcomes. B consumes checkout and source scope plus the selection revision. C binds authority to the owner, machine and repository, with current role, peer and permission checks. D binds the counter and exposure marker to the native destination window. A refused history never reaches the adapter. Omission on a clean history preserves the ordinary request. The qualified case assigns one synthetic unit per UTF-8 byte of the serialized text item, including its JSON framing. The 77 units are deterministic fixture costs. They have no provider token or price meaning.

Run `python3 -B -E tests/daemon/fixtures/repository-prefix-memory/test_fixtures.py` or the daemon CTest target `faifocode_repository_prefix_fixture_tests`. The checks compare disabled request bytes with the checked-in JSONL and compare the complete baseline with its frozen digest. A contains 96 trials and 97 attempts, including a stale failure followed by a successful retry and a compacted trial with a missing answer. Cache hit rate and cost per pass are unavailable.

## Four-arm comparison and rollback

From the repository root, generate the synthetic report with:

```sh
python3 -B -E tests/daemon/fixtures/repository-prefix-memory/treatment_panel.py \
  --scratch-parent <task-temp>
```

The runner assigns each of the 24 frozen tasks to all four arms in each of
four lifecycle strata. It balances the treatment order within each stratum.
Each turn gets its own detached worktree and scripted provider envelope. The
explicit arm uses a fixed owner lookup rule and records the summary and
evidence interactions. Automatic ranking uses words from the original task
and independent summaries. The relevance labels are used for scoring.
Refresh and handoff get different native thread identifiers, and compact
keeps the thread. The fixture also reports cold, repeated and switched
local rendering observations with provider hit state unavailable.

The JSON report includes denominators and missing fields for reads, usage
and latency, plus task-clustered, seeded 95% bootstrap intervals for the
paired differences. `measured_total` is the subtotal of known values.
`total` is the complete measurement when available. Provider and payer
splits keep handoff accounting separate. A return refusal stays in the
assigned arm. `team_returns` reports developer and reviewer separately by
actual thread outcome, with a dedicated check of the review target and
charges carried on return.

The synthetic rollback fixtures cover pass, tie, inconclusive, failed and
safety-stop decisions. A violation fences saved evidence reads and drops
invalid renderings. Restart retains the last safe stage for an isolated
stop, and restores the disabled stage for a common stop. Unknown charges,
content-free exposure markers and erasure survive. A clean request matches
the disabled envelope. The native daemon tests reopen the actual ledger
and retained-history stores with fake Codex; these supplement the scripted
stage simulation. The pilot called no live providers.

### Synthetic observations

Each arm passes 95 of 96 trials and scores 190 of 192 final fields correct.
Each has 97 model attempts, two failed attempts, and zero owner corrections.
The stale handoff attempt and missing compacted answer each score two failed
fields with zero file opens on that attempt. Every arm makes four observed
shell calls whose internal file opens are unavailable.

| Arm | Observed model opens | Host opens | Codex input / output | Median / p95 wall ms | Median / p95 first answer ms | Release decision |
| --- | ---: | ---: | ---: | ---: | ---: | --- |
| A | 95 | 0 | 1,728 / 576 | 65 / 65 | 45 / 45 | Disabled baseline |
| B | 59 | 68 | 2,136 / 576 | 68 / 68 | 48 / 48 | Hold |
| C | 59 | 68 | 2,298 / 576 | 68 / 98 | 48 / 78 | Hold |
| D | 59 | 68 | 2,280 / 576 | 68 / 68 | 48 / 48 | Test only |

B, C and D deliver prefix on 46 of 48 eligible first turns and 22 of 23
eligible later turns. Each defers 26 first turns and two later turns,
including ineligible paths. C delivers 18 lessons, with 42 owner
interactions across requests and evidence reads. D delivers 36 lessons,
all labeled relevant, and sends none on the six negative-control tasks in
any lifecycle. Host resolver reads total 3,271 bytes in each enabled arm.
Observed repeated opens are zero across all four arms. Claude handoff has
one missing attempt per arm. Codex has three calls per arm with unreported
cache counters. Whole-arm cost per pass and provider hit rates are unavailable.
The standalone arithmetic fixture measures 1,460 units and 1,200 tokens
per pass, with a 30% cached-read share.

B versus A and D versus C are inconclusive in all four strata. C versus B
exceeds the latency limit in new chat, Refresh and compact. On handoff,
attempted owner lookups exceed the limit even though delivery is deferred
and cost is unavailable. The report includes the D versus A and B paired
differences. No live evaluation, savings, or model-quality claim follows
from these scripted outcomes.
