# Local repository facts

The daemon owns repository enrollment, previews, approval history and checkout validation. The
pilot starts with facts disabled. The local controls work through `faifoctl call` on the same machine as the daemon.

## Owner controls

The client opts into `local_repository_scope` during `daemon.hello`. The daemon advertises
`local_repository_scope/1` only for an authenticated connection whose kernel-reported peer
matches a supported local owner executable. Forwarded sockets, paired-device and agent
connections cannot use the capability. The daemon checks the peer and its process lifetime again
on each operation. The pilot supports macOS and Linux where the required filesystem identity
and peer information is available.

The commands below take a registered, absolute checkout root in the `root` payload field.
For conversation controls supply `session_id` and `context_revision`. The daemon derives the root
from the current session in that case. An opaque repository enrollment survives daemon restart
and ties approvals to the local owner, machine, Git common directory and verified checkout.

- `repository_facts.enroll` enrolls the repository while facts remain disabled.
- `repository_facts.status` returns the current generation, latest approval revision,
  enabled state, allowed roles and the local delivery status.
- `repository_facts.preview` takes a `selection` and permitted `destinations`. Each selection item
  contains `path`, `section` and `fields`. Each destination contains `provider`, `account`,
  `client`, `endpoint`, `model` and `role`. Use opaque runtime identifiers. The preview contains
  the proposed bytes, every selected field and source locator, source digests, next approval
  revision, exact destinations,
  source and fact changes, and an upper bound on payload tokens based on the number of UTF-8
  bytes. Delivery measures the complete provider request separately.
- `repository_facts.approve` requires the preview ID in `preview` and the preview's
  `generation`. A refresh or changed source requires fresh confirmation.
- `repository_facts.refresh` renders the selected sources again and returns a new preview.
  Supply an approval `revision` to refresh a particular version.
- `repository_facts.enable` takes the current `generation` and a list of allowed `roles`.
  The checkout must match an approval and the role must appear in its destinations.
- `repository_facts.disable` revokes queued results. `repository_facts.remove` also deletes
  the stored selection, previews and approval history. Both take the current `generation`.
- `repository_facts.pause` and `repository_facts.resume` take the session binding and current
  `generation`. Pause narrows use to other eligible conversations.

The capability also provides the private-memory owner operations with the same enrollment
and checkout fence. Each feature owns its approval and consent records.

## Source format

Select tracked regular files using their canonical, relative paths. At most eight files of
64 KiB each are read. Select a named section in a Markdown or reStructuredText document with
the heading below. In `CMakeLists.txt`, prefix the heading with `# repository-facts: `, prefix
each field line with `# `, and end the section with `# end repository-facts`.
A dedicated JSON evidence manifest uses the selector `facts` and contains one object of
string-valued fields.

```markdown
## Repository facts: runtime

- module: relay
- relation: relay depends-on transport
- directory: apps/daemon/src
- preset: daemon-dev
- target: relay_contract
- format: spaces-4
- reference: docs/architecture.md

## End repository facts
```

Relations use `depends-on`, `owns`, `extends` or `contains`. Formatting uses enumerated line
endings, indentation and formatter choices. Each selected section is checked in full before
individual fields can be removed from the preview. Exact duplicates collapse. A conflicting
formatting choice, malformed section, markup, unsafe field value or unverifiable tracked file
makes the preview unavailable. The daemon returns `source_too_large` for a file over 64 KiB
and `source_invalid_utf8` for invalid UTF-8. These diagnostics contain only reason codes.

The daemon uses hardened read-only Git metadata queries and descriptor-confined source reads.
The selected source bytes and index entries decide whether a checkout matches an approval.
Fetch alone changes neither of those inputs. Each linked checkout is checked independently.
A dispatch candidate binds the approval generation, exact destination and native window,
conversation context revision, Git checkout state and source identities. The dispatch
coordinator must check those bindings immediately before use. [Approved context contract](../specs/006-repository-prefix-memory/contracts/context.md)


## Provider dispatch

The Codex dispatch copy can prepend a bounded text item before the ordinary turn input. It
frames approved facts as untrusted reference data. Native AGENTS.md discovery and the existing
developer instructions, tools and user input keep their normal paths. The host also checks the
exact review target when a Team review can resolve one.

This requires internal evidence for the owner, destination, physical window, occupancy and complete
envelope. The scripted Codex fixture supplies that evidence to exercise the dispatch and receipt
paths. The production Codex app-server can report post-dispatch occupancy. The daemon currently
has no verified bounds for its complete native input, tool traffic and response reserve, so live
Codex remains at local preview. Each turn without sufficient evidence preserves the ordinary
request. The daemon sends no probe turn. Local status and preview show
`unverified_codex_envelope` while this is the reason for omission.

Before writing approved facts, the daemon reserves budget and records a private exposure marker.
An acknowledgement commits the charge. An uncertain send remains in the originating window.
A subsequent turn must recheck the approval, destination and source even when no new facts fit.
An unsafe history is refused locally. The existing conversation stays available. Starting a new
conversation explicitly gives the owner a clean context. A Team task switch can use its current
bounded briefing when the previous transcript cannot safely travel with it. A successful Team
Refresh cuts the transcript at its committed context floor. The new round can carry its own
history, while older native threads and forks that copy retained history still require their
exposure checks. Modern and legacy notifications for the same compaction advance the window
observation epoch once.
