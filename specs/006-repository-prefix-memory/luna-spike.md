# Codex Luna spike

**Decision.** Check prior deliveries before reusing a native thread, even
on a turn that adds nothing. Verify first-turn capacity independently from
later usage. Keep the [pilot](pilot.md) gates unchanged. This small exercise
exposed failure modes and did not establish savings.

## Method

The owner authorized a live Codex spike. Eight read-only turns ran through
Codex CLI 0.180.0 app-server with `gpt-6-luna`, low effort and seven ephemeral
threads. The server confirmed the selected model. This exercised ordinary
text input directly. FaifoCode delivery, the private store and the proposed
budget checks were outside the experiment. No production code was needed.

The synthetic Git fixture had a README pointing to one target table and
one observation document. Each task asked for the test target and the event
that makes the assertion safe. A pass required both current fields. A missing
field counted as a failure. Local reads were permitted when needed. No search
of real project files was necessary.

| Case | Target | Event |
| --- | --- | --- |
| Spool drain | `spool_cycle_41` | `batchSettled` |
| Ferry reconnect | `ferry_pipe_73` | `leaseRestored` |
| Spool after two unstaged edits | `spool_cycle_82` | `batchDrained` |

For each original case use a fresh thread per arm, the same host guidance
and the same question. A supplied only the question. B prepended a short
reference block with both targets. C added one manually selected observation
between that block and the question. Order was A/B/C then C/B/A. The inputs
deliberately contained the facts being tested. This tests delivery and use,
not generalization or independent task success. Exclude these cases from
the held-out pilot. No automatic selector was run.

After editing both files without moving HEAD, repeat the original Spool
question with neither optional block. First use the earlier C thread, then
a fresh one. Do not give the model a hint that an edit occurred. This is a
negative control for history reuse, outside the A/B/C comparison.

## Observations

| Turn | Case | Arm or history | Correct fields | Shell calls | Input | Cached subset | Output | Turn ms |
| ---: | --- | --- | ---: | ---: | ---: | ---: | ---: | ---: |
| 1 | Spool | A | 0/2 | 0 | 12,559 | 9,600 | 5 | 1,062 |
| 2 | Spool | B | 0/2 | 0 | 12,598 | 9,600 | 5 | 1,526 |
| 3 | Spool | C | 2/2 | 0 | 12,624 | 9,600 | 13 | 3,695 |
| 4 | Ferry | C | 2/2 | 1 | 25,364 | 22,219 | 72 | 4,632 |
| 5 | Ferry | B | 1/2 | 1 | 25,315 | 25,010 | 68 | 3,898 |
| 6 | Ferry | A | 2/2 | 1 | 25,285 | 22,155 | 73 | 3,954 |
| 7 | Edited Spool | Retained from 3 | 0/2, both stale | 0 | 12,691 | 12,621 | 13 | 1,119 |
| 8 | Edited Spool | Fresh | 2/2 | 1 | 25,259 | 22,156 | 71 | 5,457 |

All eight transports completed. The totals were 151,695 input tokens
including 132,961 reported cached input tokens, 320 output tokens and
zero reported cache writes. Duration is the server's completed turn metric.
Each arm issued one shell command across two tasks. A single search may
read multiple files. Exact file opens, repeated reads, first-token latency,
cost and user corrections were unmeasured. Even the first baseline had
cached input. These counters cannot attribute a hit to the repository block.

Baseline passed one of two tasks, prefix alone zero of two, and selected
evidence with prefix two of two. The model sometimes abstained without
reading and once searched despite complete evidence. A lower read count
can accompany a wrong answer. One run per task, shared cache conditions
and answer-bearing references preclude a rollout or efficacy conclusion.

## Consequences for implementation

1. **History.** Turn 7 reproduced both obsolete facts without a new
   injection or shell call. Turn 8 read the current checkout. A clean thread
   removes this particular exposure, with no guarantee of a correct answer.
   Replay this as a deterministic dispatch test. The product must prevent
   the unsafe request before a model can answer it.
2. **First turn.** During setup the local catalog listed 272,000 tokens.
   The inspected thread start and pre-turn read yielded no usable occupancy
   or effective window. The 12 usage updates arrived after dispatch and
   reported 258,400. Neither number nor their ratio is a startup guarantee.
   Until the adapter can bound bootstrap and capacity, keep the first turn
   unaugmented and defer optional delivery. No paid probe.
3. **Measurement.** On turn 4, two updates covered 12,622 and 12,742 input
   tokens. Final cumulative input was 25,364. The last step's total of
   12,755 included its output. On turn 7, thread input rose from 12,624
   to 25,315, a delta of 12,691. Keep occupancy, turn spend and provider
   cache counters separate. Replay both shapes with scripted providers.

These findings change the [dispatch rules](contracts/delivery.md) and
[acceptance tests](tasks.md). Future live comparisons require separate
authorization. No live model call is part of regression testing.
