# Feature Specification: Repository Prefix and private Agent Memory

## Clarifications

A new agent should know where to start a change. The owner should be able to
see exactly which repository facts and personal lessons it received, why they
still apply to this checkout and how much context they consumed.

This is a proposal for local Pro workspaces. [The plan](plan.md) distinguishes
the existing implementation from the proposal in
[#1357](https://github.com/ketvietlab/faifocode/pull/1357). Both features
start off. Prefix means a short, reproducible set of approved repository facts.
Memory means individually approved private lessons. Each can be used alone.

The proposed owner decision is to pilot prefix and explicit recall on a
qualified Codex path first. Include a scripted automatic comparison in this
round. The [bounded Luna spike](luna-spike.md) is complete. Further live
quota use, automatic delivery to real users, enabling other
adapters and sharing private records require separate decisions. No training,
background inference, transcript mining, remote store or cross-machine sync.

## User Scenarios & Testing

### User Story 1 - Start work with the right repository facts (Priority: P1)

An owner selects project documents and approves a compact orientation for
agents that can read them. Test independently with two local repositories,
linked worktrees, one approved source and a synthetic build target.

- AS-001 Preview the exact facts, sources and cost, remove one fact, approve the revision, disable it and re-enable after revalidation. Saving a draft changes no turn.
- AS-002 Two authorized members on different branches with identical sources get the same facts. A dirty source in one checkout suspends only that checkout. Fetch alone changes no fact.
- AS-003 A reset, repository replacement, permission change or link swap during preparation cannot send the previous checkout's facts. A document that tries to change permissions cannot become policy.

### User Story 2 - Keep instructions and current work separate (Priority: P1)

A leader, developer, reviewer and ordinary chat start the same task with
different authority. Test independently by capturing serialized requests at
scripted adapter boundaries and varying one field at a time.

- AS-004 A change of member, task or branch alone leaves eligible shared bytes intact. Native repository instructions appear at most once through their existing provider mechanism. No role receives extra tools.
- AS-005 After Team Refresh, context reset, compact, parked task resume or provider switch the next turn resolves current inputs. No lost-history fallback quietly reuses an earlier delivery receipt.
- AS-006 A client or provider missing a safe channel, destination identity or usable counting evidence continues with ordinary prompts and explains the omission locally.
- AS-016 After an unstaged edit, a previously exposed thread is unsafe even when the new turn adds nothing. No request reaches that thread. A clean continuation excludes old facts, summaries and references.
- AS-018 A developer and a reviewer each switch from A to B and back. The developer can reach a reset threshold while the reviewer can resume the open PR. A new review head gets current evidence. Neither return can import invalid facts through a transcript.

### User Story 3 - Apply a lesson only where it belongs (Priority: P1)

An owner saves a test correction, later recalls its summary and checks a
source excerpt. Test independently with two principals, two machines, two
projects, a duplicate symbol and a held-out unrelated task.

- AS-007 Only an approved current version is eligible. Pausing, editing, expiry, contradictory evidence and source changes prevent further use until resolved.
- AS-008 An explicit request about the affected test finds the matching summary and reason. A separate read returns just the authorized evidence. An unrelated request returns nothing.
- AS-009 A teammate, a guessed ID, a copied checkout, a switched account and a denied destination cannot obtain the lesson through search, receipts, history reuse or a handoff.
- AS-010 Forget during a queued read cancels delivery. After a crash, cleanup resumes without reviving the record or exposing content in diagnostics.

### User Story 4 - Preserve room for the task (Priority: P1)

The user sends a long request with attachments while another lookup is in
flight. Test independently with a fake counter, a known window, concurrent
reservations and a crash between dispatch and acknowledgement.

- AS-011 At a budget boundary, optional data yields to required input, ordinary tools and reply space. An explicit request has priority over background selection. The user message is byte-identical.
- AS-012 A retry, simultaneous tool read, restart or compact neither double spends reserved capacity nor replays a known summary. Every actual retransmission costs context.
- AS-013 Missing, malformed, stale or cross-thread occupancy suppresses unsafe additions. Missing cache counters alone yield unknown savings.
- AS-017 A fresh thread with only catalog capacity gets no optional input. Later usage may qualify a subsequent turn. Two updates in a turn and a later turn on the same thread yield the correct separate occupancy and spend.
- AS-019 Returning to A restores A's delivery and accounting state despite an intervening task and restart. A single retained native window across tasks keeps its charges.

### User Story 5 - Decide whether reuse helps (Priority: P2)

An owner compares four treatments on the same tasks before broadening scope.
Test independently using the [frozen panel](pilot.md), known synthetic costs,
a failed attempt and a missing counter.

- AS-014 Each treatment runs in isolation. Counting retries and failures changes cost per passing task. An unmeasured cache hit cannot improve the reported result.
- AS-015 An irrelevant lesson stays out. A violation stops the affected feature. Inconclusive comparisons leave automatic delivery off.

## Requirements

### Functional Requirements

- FR-001 [US1] Provide local enrollment, source selection, preview, approval, revision, enable, pause, refresh and removal for deterministic repository facts. Covers AS-001.
- FR-002 [US1] Bind use to verified current worktree bytes and scope, independent of branch labels or remote names. Covers AS-002.
- FR-003 [US1] Validate source type, trust, identity, policy and read access again at dispatch. Reject unsafe inputs. Covers AS-003.
- FR-004 [US2] Preserve stable provider and role policy, tool order and instruction precedence before repository data and varying turn data. Covers AS-004.
- FR-005 [US2] Reconcile actual native history, context generation and destination across lifecycle changes. Covers AS-005.
- FR-006 [US2] Gate delivery by verified adapter capabilities and keep legacy behavior on unsupported paths. Covers AS-006.
- FR-007 [US3] Keep versioned records private and off by default. Require owner confirmation, source validation, conflict resolution and expiry. Covers AS-007.
- FR-008 [US3] Match task, path and symbol deterministically, return summaries before evidence and provide private delivery receipts. Covers AS-008.
- FR-009 [US3] Authorize each lookup, result and transfer. Never implicitly export personal lessons to a team or another account. Covers AS-009.
- FR-010 [US3] Revoke immediately, cancel outstanding access and complete durable erasure of controlled copies with interruption recovery. Covers AS-010.
- FR-011 [US4] Enforce one serialized turn and window budget for prefix, optional tools and memory with explicit reserves. Covers AS-011.
- FR-012 [US4] Persist atomic reservations and reconcile acceptance, rejection, unknown results, compaction and fresh windows. Covers AS-012.
- FR-013 [US4] Require sound usage and counting bounds and distinguish occupancy from cache evidence. Covers AS-013.
- FR-014 [US5] Establish the disabled baseline and compare prefix only, prefix with explicit recall and prefix with automatic recall using identical tasks and a fixed rubric. Covers AS-014.
- FR-015 [US5] Keep automatic matching experimental and apply predeclared quality, cost, latency, privacy and rollback gates. Covers AS-015.
- FR-016 [US2] Validate all prior exposures before native history reuse, including when optional delivery is skipped. Preserve the original conversation on refusal. Covers AS-016.
- FR-017 [US4] Prove bootstrap bounds before first-turn delivery. Distinguish current occupancy, cumulative thread usage, per-turn deltas and cached subsets. Covers AS-017.
- FR-018 [US2] Preserve the coordinator's role-specific context policy. Validate the chosen thread, actual checkout, current review revision and transferred material before any reuse. Covers AS-018.
- FR-019 [US4] Restore reservations and delivery records for the actual native window independently of task changes. Covers AS-019.

## Success Criteria

- SC-001 Rebuilding the same selection 100 times across two eligible worktrees produces one payload digest. Every changed-source and access-race case suppresses the invalid version. FR-001, FR-002, FR-003.
- SC-002 Four role fixtures across five active adapters preserve baseline permissions and user bytes or existing refusal. Retired Cursor sends nothing. No duplicated host copy of native instructions, wrong-generation use or new data on unsupported paths. FR-004, FR-005, FR-006.
- SC-003 Zero unauthorized, unapproved, expired, conflicting or revoked results in the isolation and interruption matrix. All successful deliveries have a local reason, source, destination and charge. FR-007, FR-008, FR-009, FR-010.
- SC-004 Zero overspends or lost reservations at the specified boundaries, including concurrent calls. No forced compact or user truncation to fit context. Unknown counters remain unknown. FR-011, FR-012, FR-013.
- SC-005 The scripted four-arm report reproduces the hand-calculated totals and stop decisions in the pilot, including missing evidence. Real-world benefit remains unproven pending a separately authorized panel. FR-014, FR-015.
- SC-006 The scripted Luna replay sends zero requests to invalid histories and zero warm-up requests. The multi-step and resumed cases charge 25,364 and 12,691 input tokens respectively without counting cached tokens again. FR-016, FR-017.
- SC-007 The [Team return cases](contracts/team-context.md) preserve valid context returns under all three reset policies. Zero wrong-thread dispatches, stale pointers, duplicate prefix sends on unchanged resumes or misplaced charges. FR-018, FR-019.
