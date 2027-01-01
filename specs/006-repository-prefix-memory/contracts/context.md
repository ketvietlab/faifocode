# What can be reused

All examples and limits are proposed for the local pilot. The daemon decides
access on the authenticated operation. No tool argument, Git text, agent role,
repository name, remote URL or matching content hash grants access.

## Common repository facts

1. **Create.** In local project settings the owner enrolls a repository and
   selects tracked, readable documentation and build manifests by relative
   path and section. Offer a preview from a bounded local parser, with no
   model call or command execution. Select up to eight files of 64 KiB each.
   Refuse oversize or undecodable input with a local reason. Never scan
   arbitrary folders. Exclude instruction files including nested AGENTS.md,
   generated output, hidden files, environment files and submodules.
2. **Review.** Show the exact proposed bytes beside each source locator,
   content digest, revision, affected scope and token estimate. Facts use a
   fixed vocabulary of architecture relations, module and directory names,
   preset and test target identifiers, formatting choices and documentation
   references. Use literal fields extracted from approved sections, validated
   identifiers and enumerated relations. Reject arbitrary prose, executable
   command lines, hidden markup, links outside the repository, control
   characters, secrets, personal data and instruction-like values. A parser or
   scanner failure excludes the source. Owner review is required even after
   validation. Review cannot override an exclusion.
3. **Edit and approve.** Add, remove or reselect source-backed fields. Show
   the diff with the approved version. A draft never affects delivery.
   Approving binds the exact selection, parser version, digests and permitted
   destinations to a monotonically increasing revision. Enable separately
   for the repository and allowed roles. Disable immediately cancels queued
   sends. Conversation pause can only narrow access. Delete removes the
   selection, cached copies and future authorization.
4. **Refresh.** Rebuild from the selected worktree on request. A changed
   input, schema or parser requires a new preview and confirmation even if
   the facts render identically. Keep prior approved versions usable only
   against their matching sources and current grants until explicitly
   superseded or removed. Never silently promote edits from another branch.
   If several revisions match, use the latest active approval for that
   selection. Source removal leaves the affected version unavailable.

### Identity and determinism

The enrolled repository has a local opaque ID bound to the verified Git
common directory identity and the owning user and machine. Verify linked
worktree registration, worktree directory identity, Git directory and
active execution root separately. Re-enroll a replacement or independent
clone, even with identical bytes. Deny ambiguous roots, moved or missing
checkouts, path aliases, traversal, symlinks, hard-linked files and escapes.
Read regular files through confined handles. Detect changes across open,
read and final validation. No Git hooks, filters or file-provided commands.

Hash the actual working file bytes with SHA-256, including unstaged changes.
Use a versioned, length-delimited manifest of canonical relative paths,
section selectors, file digests, field selection and renderer version.
Sort by field kind, path and locator in UTF-8 byte order. Deduplicate identical
facts, reject conflicting values, use UTF-8 with LF and fixed separators.
Hash the complete serialized block separately. Omit the entire block if it
exceeds the [budget](delivery.md). Never emit a changing timestamp, access
list, source digest, user ID, absolute path, branch or task in the block.

Reuse a local rendering only within one owner, machine and enrolled repository
for the matching manifest and approval. Reauthorize every source and recipient
on every use, including an identical digest hit. Attach local validation to
the specific worktree, context revision, permission revision and destination.
An authorized reviewer and developer may see the same facts without sharing
a credential, role scope, provider session or private lesson. An unreadable
source suppresses the complete selection. No fallback to a more privileged
member's cache.

### Revalidate at use

Resolve after the checkout move barrier. Capture the submitted execution
directory, context revision, worktree identity, current HEAD or unborn state,
index and working source state, consent revision and native destination.
Recheck under the dispatch guard immediately before sending, also on replay
and when releasing a held turn. On a race discard the result, release only
unsent reservations and re-resolve once. With continued churn omit optional
context. A mismatched mandatory checkout still uses existing turn refusal.

| Event | Required outcome |
| --- | --- |
| Fetch advances a remote ref only | Recheck local inputs. No remote blob enters the prompt. Same approved facts remain eligible. |
| Branch switch, reset, rebase or checkout with identical selected sources | Rebind volatile state and verify active scope. Reuse bytes only if still eligible. |
| Staged or unstaged source edit, rename, conflict or deletion | Use working bytes, never HEAD alone. Reject unmerged entries and staged deletion. A changed staged source also needs review or a clean index matching the approved bytes. |
| Dirty unrelated file | Preserve current Git state in the dynamic input where already applicable. Keep the facts if all selected sources verify. |
| Different branches with different approved versions | Resolve each against its own worktree. No use of the newest version from another branch by default. |
| Replaced root, clone, new principal or repository switch | Drop bindings and pending results. Require the destination's own enrollment and grants. |
| Team Refresh, reset, parked task, compact or provider handoff | Resolve again on the next ordinary turn under the [history rules](delivery.md). No eager replay. |

File notifications may evict early. They never replace these checks. Disabling
a selection, losing read permission or expiring consent invalidates every
dependent delivery path, including warm caches.

## Private lessons

**Local owner operations.** Use an owner-only, capability-negotiated channel
for list, preview, approve, edit, pause, search, read, revoke, forget and
cleanup status. Derive scope from the authenticated local session, verify the
current revision on writes and make retries idempotent. No remote, team,
agent or paired-device mutation. Refuse stale writes with a fresh review.
Never return content on capability mismatch.

Use private SQLite storage outside the checkout with owner-only access to
database, journals and temporary data. Partition by authenticated user,
machine and enrolled repository before lookup. Reuse a common scope check
with prefix approval, but separate records, indexes, grants and deletion.
Do not train a model, infer preferences, parse chat logs, enable sync or
copy lessons into repository instructions.

| Record | Required fields or transition |
| --- | --- |
| Explicit save | Opaque ID, version, scope, short summary, applicability, task terms, relative path, symbol or section, evidence locator and source digest. A draft is local only. |
| Owner confirmation | Show summary, reason, permitted conversation and provider account, cost estimate and retention warning. Set confirmation time and a review deadline, initially 30 days. No implicit renewal. |
| Edit or evidence change | Suspend old version. Create a draft for changed text. Changed or unverifiable evidence, clock uncertainty, expiry or conflict requires review before reuse. |
| Pause or revoke | Pause per conversation or repository. Revocation increments the grant revision and fences pending results. Re-enabling requires valid evidence and consent. |
| Forget | Fence all versions transactionally first. Remove content, dependent drafts, locators, indexes, cached excerpts, linked receipt details and pending copies. Retain only non-content accounting needed to avoid overspend. |

Test against two users on one machine, the same user on two machines, clones
with the same remote and same names, and differently modified linked worktrees.
Identical IDs in different scopes never join. Anonymous or unverifiable identity
gets no access. A team member cannot use the owner's personal permission.

### Explicit recall

The owner requests a lookup for this turn in an authorized local chat.
Use only the current task terms, explicitly selected paths and symbols.
Read permission, scope, destination, pause and deadline checks precede search.
Use bounded indexed exact lookup, at most 64 candidates. On overflow ask the
owner to narrow locally. No global text search or embeddings.

Require an exact path or unambiguous qualified symbol, or two distinct exact
task terms from the applicability list. Normalize terms with a fixed
versioned tokenizer. Score path 4, qualified symbol 3 and each distinct term
1 up to 2. Reject contradictory selectors, ambiguous symbols and scores
below 2. Revalidate evidence in the active checkout. Suppress duplicates of
current instructions, prefix facts and delivered versions. On conflicting
lessons or a conflict with current evidence, withhold both and show the owner
the disagreement. User intent and current instructions always win.

Sort by descending score, then evidence specificity, then opaque ID. Show
up to three local matches with source and match reason. Send only the intact
summaries the owner selects for this turn. A separate owner action may send
one minimal validated evidence excerpt for a selected version without the
summary. Recheck access even for a known ID. Missing and denied IDs have the
same empty response. Limit to one search and one evidence selection per turn.
Screen summaries and excerpts for secrets, personal data and embedded
instructions. No raw transcripts, logs or unapproved sources.

Receipts are local and bounded. Show object type, version, reference, reason,
destination, estimated and measured tokens when available, and outcome
including omitted or unknown. Reauthorize before showing referenced content.
Diagnostics contain aggregate counters and reason codes only.

### Deletion and transfer

Persist a revocation marker before cleanup. Retry interrupted cleanup on
restart, including private journal residue and derived data. Apply
[deletion propagation](../../../docs/daemon-architecture.md#permanent-deletion-propagation-and-provider-cleanup)
to dependencies when a source is deleted. Expose unfinished cleanup locally.
Never promise erasure of previously delivered provider history, owner-created
copies or backups outside application control. Offer a clean conversation.

No added payload in generic transcripts, logs, tool traces, shared caches,
exports or handoff files. Track exposure before dispatch, including unknown
acceptance. Generated replies may quote data. Treat exposed history and all
derived summaries, parked contexts, forks and transcript references as
restricted. Exclude them from automatic transfer and shared projections.
When separation cannot be proven, do not deliver private content on that
transport. A switch uses a clean history without restricted material or
requires an owner-reviewed safe handoff. Never silently discard a required
handoff. See [delivery](delivery.md) for the refusal path.
