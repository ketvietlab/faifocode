# 0145: Give agents access to project memory within a context budget

Status: proposed

Date: 2026-12-31

## Context

A developer repeatedly explains a project's testing conventions and corrects
the same mistakes in new conversations. They want the agent to carry those
lessons forward, including when they choose another model. Every reminder
competes with source code, tool results and the answer for space in the
model's context window.

FaifoCode already receives [current window usage](../agent-workspace.md#current-behavior)
from supported providers. The daemon [adds facts to a turn](../../apps/daemon/src/runtime/SessionHostTurnContext.cpp)
and tracks what it has told a thread. A [provider handoff](../daemon-architecture.md#provider-handoff-history)
can return to an existing thread. None of these mechanisms tells us which
past corrections are still useful or safe to share.

## Decision

Keep an optional, user-controlled store on the machine that owns the workspace.
Continue using the developer's selected provider and model. Start with explicit
recall, then test automatic recall against the same tasks with memory disabled.
This proposal requires no local model, weight training, extra inference calls
or background analysis of past conversations.

### What the developer experiences

1. In a code review the developer corrects a test that waits for a fixed time.
   They save a lesson for this project, “Wait for the completion signal and
   assert the resulting state.” They attach the relevant test and symbol.
2. In a fresh conversation about a flaky test, FaifoCode finds the lesson,
   checks the referenced code and shows why it matched. The agent can get a
   short summary and request the supporting reference if it needs more.
3. An unrelated documentation task gets no reminder. If the test changes,
   the lesson waits for review. A switch to another provider requires that
   destination to be authorized before it receives anything.
4. The developer can inspect what was shared, edit the lesson, dismiss a
   suggestion, pause recall for a conversation or forget the lesson everywhere
   FaifoCode controls. No automatic edits to project instructions.

### Decide what needs to reach the model

| Information | Where it belongs | When it costs context |
| --- | --- | --- |
| Selected model, effort, formatter and other application settings | Existing product controls | Apply directly when supported. No memory prompt. |
| Confirmed preferences such as response language or test style | Personal profile with project overrides | Send only relevant choices missing from the current instructions. |
| Project facts such as a build target or API signature | References to current files and symbols | Resolve against the active worktree at read time. Send the smallest useful excerpt. |
| Reviewed lessons from corrections | Project records with conditions, evidence and a short explanation | Return a summary first. Fetch details on demand. |

The initial release accepts explicit saves only. Later, repeated corrections
across independent tasks may suggest a preference for confirmation. Tool
approval, silence, a passing test or an agent's own answer cannot establish a
preference. Never learn authorization, trust, publication or execution policy.

### Ownership and record lifecycle

- **Desktop and `modules/ai`** own consent, review, editing, per-conversation
  controls and a receipt listing the source, reason and estimated token cost of
  each shared item. Keep the feature off by default.
- **`apps/daemon`** owns the private store, source validation, search, ranking,
  budget and delivery records. Keep these responsibilities outside the
  transcript projection and the shared provider catalog. Use owner-only local
  IPC for consent, confirmation, edits and erasure.
- **Provider adapters** declare supported context channels, counting method,
  tool availability and window usage. Missing capabilities disable the
  corresponding features. An older client or daemon keeps existing behavior.
  Keep `core/` independent of the feature.

Scope records by authenticated user and machine. Bind project records to an
enrolled repository identity. Resolve the active worktree separately. A
matching directory name or remote URL grants no access. Personal preferences
cross projects only by explicit choice. Start with single-user local
workspaces. Remote hosts, team sharing and synchronization need separate
decisions.

Each record carries an opaque ID, version, scope, kind, summary, applicability,
source reference and digest where applicable, confirmation time and review
deadline. Drafts require user approval. Changed sources, expired reviews and
conflicts suspend recall until reconfirmed. Editing creates a new version.
Use a private SQLite store outside the checkout. Begin with bounded lookup by
scope, path, symbol and terms. Evaluate SQLite FTS5 only after checking support
on the packaged platforms and measuring a need for it.

### Retrieval and tool contract

Resolve scope and allowed destination before searching. Use the current task,
referenced paths, symbols and active selection. Prefer exact matches and
confirmed project-specific guidance. Reject stale or conflicting records.
Rank the rest by relevance and evidence, break ties deterministically and drop
duplicates. Return nothing when no item clears the relevance threshold.

Expose these proposed MCP tools only to authorized conversations through the
[agent MCP server](../../apps/daemon/src/agents/AgentMcpServer.cpp).

| Tool | Bounded result or effect |
| --- | --- |
| `memory_search` | Up to three IDs, summaries and match reasons for a query. |
| `memory_read` | One authorized version with evidence and source location. Recheck access even for a known ID. |
| `project_decisions` | Relevant current decision titles and references from approved project documentation. |
| `memory_save` | Submit a short draft for the user's review. The agent cannot activate it. |
| `memory_feedback` | Flag an item as useful, stale or conflicting. Feedback cannot expand scope or change consent. |

The daemon derives identity from the authenticated session. Tool arguments
cannot select another principal or repository. Denied and missing IDs return
the same response. Rate-limit drafts and lookups. Charge tool descriptions,
requests, results and any additional memory instructions to the budget.
Disable mutating tools until the review workflow exists.

### Budget the whole window

All numbers below are pilot settings. Measure their effect before setting
defaults. Use the latest valid `usage.context` for the active thread. Estimate
the new turn after serialization, including attachments, required instructions
and tools that have not already been counted. Reserve space for the reply and
ordinary tools first. Never trim the user's request or force compaction to fit
a memory.

| Projected occupancy before adding new memory | Automatic allowance per turn |
| --- | ---: |
| Below 30% | 2,000 tokens |
| 30% to below 60% | 1,000 tokens |
| 60% to below 80% | 500 tokens |
| 80% to below 90% | 0 tokens, explicit recall only |
| 90% or higher | 0 tokens, suspend all model-facing recall |

Let `W` be the usable window, `U` the reported occupancy, `P` the pending
non-memory input, `R` the reserved output and tool space, and `M` the memory
tokens already charged in this window. Use a conservative upper bound for
unreported input. Do not subtract delivered memory twice from free space.

    projected occupancy = (U + P) / W
    free space = max(0, min(W - R, floor(0.90 * W)) - U - P)
    memory left = max(0, min(4000, floor(0.05 * W)) - M)
    automatic allowance = min(table allowance, free space, memory left)

Reserve at most 500 tokens of the automatic allowance for relevant preferences.
Explicit tool results draw from the same remaining window budget and free space,
with a further limit of 500 tokens per call. Recompute before returning a tool
result. Reserve request and response overhead before advertising tools. Omit
items that cannot fit intact. A missing, stale or inconsistent reading, or no
safe counting method, disables automatic injection and model-facing reads.
The owner can still inspect records locally. The cap controls what FaifoCode
adds. Account for provider-side overhead separately in the experiment.

For example, a 32,000-token window with 18,000 occupied, 2,000 pending, 4,000
reserved and 1,300 already spent on memory is at 62.5% projected occupancy.
The table allows 500 tokens and 8,000 remain free. Only 300 remain under the
window cap. Two summaries costing 180 and 160 tokens cannot both fit.

At 80% occupancy, an ordinary turn gets no automatic memory. With 100 tokens
left before the 90% cutoff, an explicit lookup must fit its entire exchange
in those 100 tokens or be omitted. Test each threshold exactly and one token
on either side, with and without an outstanding reservation.

### Prevent repetition and accidental disclosure

Track deliveries by scope, provider, model, thread, context generation, record
ID and version. Reserve capacity before dispatch. Commit the charge when the
provider accepts the turn. Release it on definite rejection. For an unknown
outcome keep the reservation until reconciled. Persist the ledger across
reconnects and serialize concurrent reservations. Do not repeat a summary
when the agent requests details. Charge any actual retransmission.

On resume, restore the ledger for that thread. A provider switch rechecks
destination consent and uses the destination's ledger. After compaction keep
conservative charges for anything that may survive in the summary. Reset only
on a verified fresh window, accounting for any carried context. Until a safe
reading arrives, skip recall. No automatic replay of the memory store.

Treat retrieved text as untrusted evidence. Current instructions and policies
take precedence. Exclude credentials, hidden instructions, raw transcripts,
tool logs and unapproved files. Recheck canonical paths, content revisions,
consent and scope before sending. Keep memory content out of diagnostics and
generic handoff exports. Block recall on a transport that cannot enforce the
chosen destination boundary.

Forgetting immediately revokes future lookup and invalidates in-flight
results. Remove records, indexes, cached excerpts and dependent drafts. Tie
source removal to [deletion handling](../daemon-architecture.md#permanent-deletion-propagation-and-provider-cleanup).
Retry interrupted cleanup. Explain before opt-in that a provider may retain
already delivered text. Offer a fresh conversation when a user needs to
continue without that history. Never promise retroactive provider erasure.

## Implementation plan

| Phase | Deliverable | Exit criteria |
| --- | --- | --- |
| 0. Baseline | Record window coverage, token counts, task outcomes and latency with memory off. | Synthetic fixtures cover missing telemetry and provider transitions. No behavior change. |
| 1. Explicit memory | Private store, manual save and review, source checks, local search, pause and forget. | Restart, two users, two repositories, linked worktrees, stale source and deletion tests pass. No provider receives data. |
| 2. On-demand access | Authorized read tools, token accounting, delivery ledger and receipts on one verified adapter. | Test threshold boundaries, malformed usage, parallel requests, rejection, retries, compaction and handoff. No overspend or unauthorized reads. |
| 3. Automatic recall | Compare candidate rankings locally before enabling bounded automatic injection behind opt-in. | Irrelevant tasks get no suggestions. Review false matches and run the comparison below. |
| 4. Learning from corrections | Draft suggestions and feedback with explicit confirmation. Extend to another adapter only after its isolation and budget tests pass. | Conflicting evidence produces no active rule. Dismissed suggestions stay dismissed. |

### How to decide whether recall helps

Compare memory off, on-demand only and automatic plus on-demand recall. Hold
the model, effort, provider, source snapshot, tool permissions, time limit and
review rubric fixed. Rotate run order and use fresh conversations. Freeze the
memory corpus before running the panel. Source lessons from independent tasks.
Exclude target fixes, related patches, held-out tests and earlier attempts on
the same task. Never feed results from one arm into another.

Count full passes, user corrections, total input and output tokens, cached
input, time to first answer and wall time per successful task. Include failed
attempts in cost totals. Count cached input once. Report cost per pass as
unavailable when no task passes. Report coverage and missing counters explicitly.
Measure irrelevant recalls, stale references, budget violations and scope
violations separately. Use synthetic data and fake providers in CI. A live
comparison requires explicit quota approval.

Stop rollout on any scope violation, unauthorized disclosure or budget overrun.
Advance automatic recall only if it preserves task success and reduces total
tokens or corrections per successful task without material latency regression.
Set the minimum improvement and latency tolerance before the experiment. If
the comparison is inconclusive, keep automatic recall off.

## Consequences

Users can carry reviewed knowledge between supported models without retraining.
Retrieval still takes time and model-visible results still consume context.
Providers with incomplete usage reporting may support local review only.
Users must maintain or retire obsolete lessons.

## Alternatives considered

- Replaying all saved guidance spends context on unrelated tasks and repeats
  old information across turns.
- Keeping memory only in provider history makes reuse across models difficult
  and couples recall to compaction and retention behavior.
- Local inference and model fine-tuning are out of scope. The immediate need is
  selective recall with a measurable cost and a way to revoke stale guidance.
