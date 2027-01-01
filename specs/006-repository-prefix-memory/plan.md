# Implementation Plan: Repository Prefix and private Agent Memory

## Summary

Give agents a small, owner-reviewed map of the active checkout. Offer a
separate way to recall a relevant private lesson. Keep the user's task intact,
even when the model has little space left. Measure reduced reading and better
outcomes independently of provider caching.

**Proposed MVP** — Single-user local Pro. Two independent switches, both off.
Deterministic source-backed prefix for eligible conversations, local memory
management and owner-requested summary or evidence on one verified Codex path.
Start with local inspection wherever a destination cannot meet the contract.
The [delivery rules](contracts/delivery.md) and [data rules](contracts/context.md)
apply to every path. A [scripted pilot](pilot.md) evaluates automatic selection
without enabling it in production.

### What the Luna spike changed

The [eight-turn live spike](luna-spike.md) reproduced stale answers after
an uncommitted edit on a continuing thread. Two gates now apply before E
can deliver facts and before F can deliver lessons.

- **History safety.** Recheck the source and grant of earlier deliveries
  even when this turn selects nothing. If prior material is invalid and
  might survive, block reuse and offer a clean continuation.
- **First-turn eligibility.** In the tested configuration usable occupancy
  arrived only after sending. Start with local preview and an ordinary
  unaugmented first turn unless the adapter independently proves capacity
  and a conservative bootstrap bound. Report first-turn coverage separately.
  A later eligible turn cannot count as a successful first-turn delivery.

The selected lesson supplied an answer field in each case. The spike gives
no estimate of general task improvement. It does not qualify a live adapter.

### Returning to a task or review

Developer and reviewer conversations routinely alternate between tasks.
Follow the [Team context contract](contracts/team-context.md) before E
enables a prefix. The coordinator decides which native thread is eligible.
Validate the chosen history and any data crossing into it. Restore its own
budget. A valid return to an open PR keeps the reviewer's previous findings
and gets the current review target without repeating the same prefix.
Switching tasks grants no access to personal lessons.

### What approval would decide

1. Use this feature as the implementation specification for the common
   prefix and private memory. Give repository data ordinary evidence status.
2. Prefer local owner controls and an explicit per-turn recall action for the
   first release. An agent cannot grant itself access. Team roles can use
   approved common facts. Private lessons start in individually authorized
   ordinary chats only.
3. Adopt the proposed caps and pilot gates as experiments. A passed simulation
   proves accounting and controls only. Further live traffic requires explicit
   quota authorization, then a separate rollout decision.

### Relationship to the two proposed ADRs

[#1357 at b8641da](https://github.com/ketvietlab/faifocode/pull/1357)
proposes Agent Memory in a document. It supplies the lifecycle, local ownership,
evidence checks, delivery ledger and staged experiment. None of those features
is assumed to exist on the baseline.

| Topic in #1357 | Single contract if this plan merges |
| --- | --- |
| Confirmed, scoped lessons and private SQLite | Keep. Only explicit project records in this round. No preference inference or global profile. |
| Project facts and decision lookup | Move stable facts and approved references to the prefix. Resolve live code only in the actual worktree. No second facts store. |
| Search, read and draft tools | Keep summary-first search and a separate evidence read behind owner actions. Defer agent-facing MCP tools, draft suggestions and feedback until separately reviewed. |
| Memory-only allowance | Share the same window cap across prefix, recall, extra schemas and all related exchanges. Keep the occupancy cutoffs. |
| Three comparison arms | Add prefix only, freeze one corpus and compare each increment. Automatic remains a scripted experiment. |

[#1373](https://github.com/ketvietlab/faifocode/pull/1373) also proposes
ADR 0145 for an unrelated topic. This plan assigns no ADR number. Before
merging either conflicting ADR, the maintainers should reserve 0145 for the
unrelated proposal if still free and fold #1357 into this specification,
closing it as superseded after owner approval. If both must land, give the
second a free identifier checked against integration and open PRs, update its
index, status and inbound links, and have the memory ADR point here for norms.
If #1357 lands first, reconcile its decision in a reviewed follow-up before
implementation and renumber the other proposal. Avoid two maintained budget
tables. This PR changes neither proposal.

## Technical Context

### Baseline on integration at 5b76a275e

- [ADR 0114](../../docs/decisions/0114-agent-teams.md#prompt-prefix-reuse-across-providers)
  separates stable guidance from identities and tasks.
  [SessionHostAgents](../../apps/daemon/src/runtime/SessionHostAgents.cpp)
  builds messaging and role instructions from
  [AgentInstructions](../../apps/daemon/src/agents/AgentInstructions.cpp).
  [SessionHostTurns](../../apps/daemon/src/runtime/SessionHostTurns.cpp)
  waits for checkout moves, starts from original input, appends current shared
  Team rules and initial identity as applicable, and selects the adapter.
  Keep these semantics. Add the optional evidence to a transient dispatch copy
  after scope resolution, without editing the journaled user input.
- [CodexAdapter](../../apps/daemon/src/providers/CodexAdapter.cpp) augments
  developer instructions at thread start and resume.
  [ClaudeAdapter](../../apps/daemon/src/providers/ClaudeAdapter.cpp) combines
  host guidance for the SDK. [AcpTurns](../../apps/daemon/src/providers/acp/AcpTurns.cpp)
  tracks a host-guidance digest by session, records successful sends and
  clears it after compact. [Architecture](../../docs/architecture.md)
  documents a possible missing initial identity on fallback to a new ACP
  session. A successful host-guidance send cannot prove repository delivery.
  The [retired provider contract](../../docs/retired-provider-contract.md)
  takes priority over historical Cursor adapter examples in the ADRs.
- [SessionHost](../../apps/daemon/src/runtime/SessionHost.cpp) projects
  usage into context events. Modern and legacy Codex events differ.
  [ADR 0021, economic compact window](../../docs/decisions/0021-economic-compact-window.md#agent-cli-cache-evidence)
  explains the cache evidence limits. Preserve native compaction, routing,
  TTLs and account choices. No cache-key override.
- [Team Refresh](../../apps/daemon/src/runtime/SessionHostTeamRefresh.cpp),
  [context reset](../../apps/daemon/src/runtime/SessionHostContextReset.cpp),
  [task resume](../../docs/decisions/0142-team-member-resumes-task-context.md)
  and [provider handoff](../../apps/daemon/src/runtime/ProviderHandoff.cpp)
  have different history semantics. Refresh starts developers and reviewers
  fresh and uses a handover for the leader. Handoff can include assistant
  output. Filtering only tool events would miss quoted private content.

## Constitution Check

[AGENTS.md](../../AGENTS.md) and the [constitution](../../.specify/memory/constitution.md)
apply. This branch contains public planning documents only. No new dependency,
runtime capability, task dispatch, consent or quota authorization comes from
these files. The owner approves the exact planning merge. Use the existing
Team coordinator, assignments, worktrees, review and merge evidence. Each
group in [tasks](tasks.md) owns one independently reviewable PR, with source
IDs linked to [requirements](spec.md). Recheck scope and evidence at handoff.

Keep Lite independent. Exclude secrets, personal information, real prompts,
machine paths and private service details from artifacts. Use synthetic
fixtures and scripted providers. A role or repository file cannot confer
authority. No amendment to the constitution is needed.

## Project Structure

| Owner | Change boundary |
| --- | --- |
| Pro desktop and `modules/ai` | Local review, controls, selected evidence, destination preview, receipts and deletion status. Reuse native kit controls and existing settings conventions. |
| `apps/daemon` | Separate source resolver, private records, access checks, delivery planner and durable accounting from SessionHost orchestration. Expose only capability-negotiated, authenticated local owner operations. |
| Provider adapters | Report independently verified capabilities and envelope costs. Serialize approved data at ordinary evidence precedence. Keep unsupported requests unchanged. |
| Pro tests and docs | Scripted adapter captures, temporary Git fixtures, accounting tests, owner flow and pilot. Update architecture, protocol, testing and project status with each implemented boundary. |

Keep private storage out of worktrees, provider catalogs, transcript projection,
shared team state and search indexes used for other purposes. No changes to
`core/`, hosted services, remote clients or provider model settings.

## Delivery and verification

A freezes the baseline and common interfaces. B (prefix), C (private records)
and D (accounting) can proceed independently after A. E joins B and D at
dispatch. F adds explicit recall after C and E. G runs the scripted comparison
after F. A through F form the MVP. G is a release evaluation, with no switch
that can turn on live automatic recall.

For each group build only affected targets and run related tests per
[selective build](../../docs/testing.md#selective-build), including affected
consumers of any contract. Use the Pro development preset and check standalone
daemon targets for daemon changes. Check local control accessibility, theme
and zoom when touching UI. Record commit, targets, passed, failed and omitted
checks and public-tree evidence. Apply repository formatting, secret checks
and boundary checks. Follow the [promotion process](../../docs/release-process.md)
for broad CI. No live providers in development or CI.

Unsupported versions advertise no new feature. Pause delivery first on
rollback, invalidate queued outputs and retain deletion and ledger recovery
until settled. See [pilot gates](pilot.md) for stop conditions.
