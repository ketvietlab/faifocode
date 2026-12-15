# Pairing without a second approval

Status: accepted.

## Problem

Pairing a phone with a Mac, or Desktop with a Linux machine, had two steps after the
scan. First the user compared a six-character confirmation code on both devices. Then
they approved the claim on the host: "Yes, connect this device" in Connections, or
`faifoctl pairing approve TICKET_ID CLAIM_DIGEST` on Linux, followed by "Check
approval" in Desktop. Holding the QR code or the pairing link is already the user's
consent, and the extra steps made connecting a Linux machine hard to finish.

## Decision

1. **The host approves the claim by itself.** When the daemon creates a pairing ticket
   (`remote.pairing.create`), it watches that ticket every two seconds until the ticket
   expires, ends, or 15 minutes pass. When the ticket is claimed, the daemon recomputes
   the claim digest from the claimed keys. If the digest matches, the daemon approves
   that claim and pins the device, as `remote.pairing.approve` did. If the digest does
   not match, the claim is never approved and the watch ends. Revoking the ticket stops
   the watch. `remote.pairing.approve` and `faifoctl pairing approve` remain for older
   clients.
2. **Connections shows the result, not a question.** After a scan, the pairing dialog
   says the phone is connecting and closes once the ticket is approved. It shows no
   confirmation code and has no approve button.
3. **Desktop pairs a Linux machine from one pasted link.** In the Relay mode of
   "Connect a Linux machine", pasting the `ketplus://pair` link from
   `faifoctl pairing create` claims the ticket. Desktop then waits for the Linux daemon
   to approve, and pins the host keys the link named (#88). There is no "Check link",
   identity checkbox or "Check approval". Signed in with the Relay entitlement, the card
   opens on the Relay mode unless an SSH host is named.

## Security consequence

The pairing secret in the QR code or link is issued by the hosted service, so the
service knows it too. Before this decision, the confirmation code compared on both
devices stopped a malicious service from claiming a ticket with its own keys. That
protection is now gone: a service that claims a ticket before the user's device does
is paired with the host. It can then read the session keys that the host wraps for
paired devices.

The rest of the pinning model is unchanged. Host keys still come only from the QR code
or link. A device is pinned only from a claim whose keys reproduce its digest. A pin
is never taken from a later service answer. The trust boundary in
`docs/daemon-architecture.md` ("Devices are pinned, never taken from a service's word")
now names this exception.

To restore protection against a malicious service without bringing back the approval
step, the host would add a second secret of its own to the QR code or link, one that
never passes through the service. The claiming device would then prove it holds that
secret over its keys. This needs the hosted service to carry the proof in the claim,
and the mobile app to send it.
