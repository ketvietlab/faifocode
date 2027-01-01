# 0145: Private relay tunnels for agent preview servers

Status: proposed

Date: 2027-01-01

## Context

An agent starts a web server on a remote machine. Opening its localhost link
on a phone addresses the phone itself. The owner wants one conversation link
that works on all authorized devices, even after the desktop that started the
job closes.

[Atlas Live](../daemon-architecture.md) already carries encrypted streams to
registered loopback ports. Its [runtime](../../apps/daemon/src/atlas/AtlasLiveRuntime.cpp)
replaces the previous tunnel on attachment. A preview needs several simultaneous
viewers. A development server can also accept writes, expose source files or
run commands. Permission to view a static Atlas cannot authorize that access.

## Decision

Propose a machine-scoped preview owned by FaifoEngine. A preview identifies
one approved server launch. Each device opens its own short-lived attachment.
The host connects outbound to the relay. No inbound firewall rule, public
listener or desktop intermediary is required.

### Publish a server

1. An agent requests a preview for a server it started in a
   [managed job](0127-daemon-background-tasks.md). Terminal output can suggest
   a port. A printed URL alone cannot authorize publication.
2. The engine checks the loopback HTTP listener against the job's process
   identity and launch generation. Refuse publication if ownership cannot be
   established. A viewing device cannot supply an arbitrary host, port or URL.
3. The owner approves the workspace, job, port and device audience. An explicit
   owner policy may preauthorize matching launches. Pairing alone grants no
   access to arbitrary local services. Publishing never runs a project command.
4. Return a link containing an opaque preview identifier and an optional
   relative path. Keep keys, credentials and grants out of the link. Show
   machine, job, visibility and availability alongside it. Opening a copied
   link requires the same authorization as opening the conversation card.

Revalidate the actual listener on each connection before sending application
bytes. A different process taking the same port cannot inherit the link.
Require a new preview after a server restart. If a platform cannot reliably
bind connections to the approved listener, leave publishing disabled there.

### Open one link on several devices

A compatible client resolves the link against the owning machine. The hosted
service and engine check the current device grant. Each attachment gets a
fresh channel, keys and bounded stream budget. Opening another attachment
cannot evict existing viewers. Reconnects renew authorization and never
automatically replay writes.

Reuse the applicable parts of the [Atlas transport](../../apps/daemon/src/atlas/AtlasLiveTunnel.cpp)
under a separate preview capability. Separate grants, channels and origin
registries by purpose. Preserve [Atlas consent](0128-atlas-renderer-per-launch-consent.md)
and [stream completion](0084-finish-atlas-stream-after-final-drain.md).
Older clients show an unsupported preview. Never fall back to public exposure.

Carry preview bytes on connections separate from conversation control traffic.
Open data channels on demand. Support HTTP, streaming responses, SSE and
WebSocket upgrades with backpressure and per-device and per-host limits.
The relay forwards end-to-end encrypted payloads and can observe routing
metadata, timing and volume. Exclude bodies, cookies, query strings and
credentials from logs.

### Browser isolation and lifetime

Give each preview an isolated browser origin and storage context. Different
ports on one hostname do not isolate cookies. Validate Host and WebSocket
Origin, restrict the local bridge to its authorized client and keep native
privileges out of page scripts. Preserve development server host checks.
Redirects must never expand the set of forwarded destinations.

Prefer relative URLs. A frontend and API on different ports need explicit
path mappings to independently verified and authorized targets. Hard-coded
localhost URLs in page scripts still address the viewing device.

Closing a viewer releases only its attachment. Revoking a device closes its
streams and prevents reconnection. Expiring grants bound stale access when
revocation cannot be delivered. Stopping sharing closes all attachments and
invalidates the link while the server keeps running. Job exit, loss of listener
ownership, machine revocation or sign-out ends publication. A stale conversation
card reports that the preview is unavailable.

## Consequences

The proposed first milestone covers paired desktop and mobile clients.
Whether Safari or Chrome must open the link without an installed client in
the first release remains open. A conventional HTTPS reverse proxy would see
plaintext. That mode needs a separate trust decision covering authentication,
browser isolation and disclosure. Anonymous links and invitations to other
users are outside this proposal.

The daemon owns job verification and lifetime. Shared transport belongs in
Pro modules. Clients own link handling and sandboxed viewing. Hosted authorization
and forwarding require coordinated work by their owners. Before implementation,
agree on capability negotiation, grant expiry, quotas and supported listener
verification on each host platform.

### Acceptance scenarios

- Open a Linux-hosted preview on a desktop and phone together. Close the desktop.
  The phone continues receiving updates. Repeat with a Mac host.
- Exercise nested routes, cookies, uploads, SSE and hot reload. Switch networks
  during a write and confirm it is never automatically repeated.
- Deny a copied link on an unapproved device, a forged terminal banner, an
  unrelated listener, a reused port and a cross-origin WebSocket attempt.
- Revoke one of two viewers. Only that viewer loses access. Stop sharing and
  verify local access still works. Stop the job and verify the old link fails.
- Saturate preview traffic while exchanging conversation commands. Verify bounded
  queues and responsive control traffic. Recheck Atlas compatibility separately.

## Alternatives considered

- **SSH port forwarding** requires a route and credentials on each client and
  does not provide a portable conversation link.
- **A single Atlas attachment** disconnects the first viewer when another
  attaches and conflates viewer consent with access to a development server.
- **Public links by default** expose services designed for local use and
  change the trust boundary for their content.
