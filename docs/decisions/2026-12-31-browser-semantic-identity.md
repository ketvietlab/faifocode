# Document-scoped identity for browser semantic views

Status: implemented

Date: 2026-12-31

## Context

The browser worker observes and acts in a session with `browser.v0`. A semantic
view needs IDs that survive reordering and continuation. Two different rows
can contain identical controls, and a DOM mutation can happen between the
collection of a descriptor and the creation of a Playwright handle.

## Decision

Register one context init script before creating pages, including popups.
It runs in the main frame's main world and captures the original WeakMap
constructor, uncurried get and set, and the native Element identity check.
It installs a read-only factory. Each call owns a private weak mapping and
counter. Only the worker retains its allocator, through one `JSHandle` per
observed page. A missing factory produces `SEMANTIC_VIEW_UNAVAILABLE`.

Traverse the composed DOM synchronously in that same world. The returned
collection pairs each ID, parent and descriptor with the actual DOM object.
Extract handles only for refs that fit in the response. Verify the complete
bounded view and exact element IDs before issuing refs. Before acting, verify
that the captured handle still identifies the same element in the scoped
semantic parent chain, with the same target fingerprint and row context.
Detached or replaced elements fail. Reordering an intact row preserves the
individual IDs even though the order of the tree can change.

A continuation keeps the version, scoped digest, offset and keys already
shown. A tree or subtree also occupies the page's single redacted baseline
slot, capped at 256 KiB. Changes can use the slot once the continuous chain
delivers the complete tree. The next call rechecks all collected nodes including undisplayed ones.
A continuation advances to a new snapshot and releases the previous snapshot's
action handles. Exceeding the 4096-node scope limit requires a narrower read.

Use [ADR 0020](0020-browser-page-diagnostics.md)'s main-frame CDP full-load
signal to release the allocator and continuation. While CDP attaches or if it
cannot classify a navigation, treat the Playwright frame event as a document
change. Same-document navigation confirmed by CDP keeps the
allocator. Stop, crash, page closure and session closure release it and end
that generation. On a full or uncertain load the worker may retain the last
CSS scope and read limits to produce a reset in the same scope. Subtree keys
expire with their document. ElementRefs still follow the ordinary snapshot
lifecycle. Inspect self binds a current key to an exact handle after verifying
the version and scope, using the existing snapshot's handle budget.

## Consequences

Playwright 1.63 exposes `evaluateHandle` in the main world for this operation.
The browser cursor's CDP isolated world has its own lifetime. Page scripts may
call the factory but obtain only independent state. Exact handles bind worker
refs to DOM objects. As with other observation modes, page-supplied text and
semantics remain untrusted, and pages can change their own UI and behavior.
The worker releases temporary collection and extraction handles on success,
failure and Stop. Legacy summary and full capture evidence use their existing
selector and descriptor behavior.
