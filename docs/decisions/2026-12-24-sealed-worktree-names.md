# Worktree names are sealed with one key per machine

Status: accepted
Date: 2026-12-24

## Context

A machine lists its worktrees so that a phone can start a conversation in one that has none yet. The
names of conversations travel sealed to the paired devices. This extends the same protection to the
names in the worktree list: the repository's and the worktree's folder name.

A worktree without a conversation has no session key, so the list needs a key of its own. Three things
make that key different from a session key:

- It belongs to the machine, not to a conversation, and outlives all of them.
- Every heartbeat uses it, so it must not add credential store writes or make an unchanged heartbeat
  look changed.
- A device that loses its pairing must not be able to read names published afterwards.

## Decision

**One key per machine.** `WorktreeCatalogKey` keeps it in the OS credential store beside the session
keys, as the key of the reserved id `worktree-catalog:<machine id>`. It uses the existing envelope,
algorithms and signatures (`modules/remote/src/cloud/WorktreeCatalogSeal.h`); only the associated data
is new, and it binds an envelope to its machine, repository, worktree and key.
`tests/fixtures/worktree-catalog/v1.json` holds the vectors that every client shares.

**A key is replaced, never changed.** Its generation is the time in seconds, raised when needed so that
it always increases. Devices accept only the newest one.

| Event | Effect |
| --- | --- |
| First paired device | A new key, wrapped to it |
| Another device is paired | The same key, wrapped to it at once |
| A device that has the key is revoked, removed elsewhere, or has new keys | A new key without it; nothing new is sealed with the old one |
| A revoked device that the device list still names | No key until it is paired again on this machine |
| The device list or the pins cannot be read | Nothing: that is not a removed device |
| Another account, machine, machine key or hosted service | A new key |
| The stored key or its record is missing or damaged | A new key with a later generation |
| The hosted service holds a later generation | A new key after that one, at most three in a row, then an hour's wait |
| Sign-out | The key and its record are removed |

A number the hosted service reports counts only when it is a whole number that JSON carries exactly and
that leaves room for later ones.

**Names are sealed only once the hosted service holds the key**, since no device could open them before.
While a new key waits, a row whose names did not change keeps its earlier envelope, which the removed
device could read anyway; a new or renamed row goes without a sealed copy. An envelope is reused byte for
byte while its names and key stay the same, so an unchanged heartbeat stays unchanged.

**Every heartbeat that lists worktrees goes through one function**, because a row sent without its sealed
names loses them. When the credential store cannot be read, the heartbeat waits instead. This includes the
heartbeat that announces a prepared conversation. It used to send an empty list, which hid the machine's
worktrees from phones until the next full heartbeat.

**Older services keep working.** Both sides announce `worktrees.sealed/1`. Without it nothing new is sent.
After a restart, a key the service accepted before seals from the first heartbeat, before the service has
answered again.
A heartbeat refused for its sealed names is sent again without them, so the machine stays online. The
repeat carries no readable name either; remote status reports `names_refused` and Desktop says why
devices may show no names. After
another refusal of a heartbeat the names are blamed only if the same heartbeat is accepted without them.
The daemon tries again an hour later and after a sign-in.

**Desktop shows the names the host signed.** It reads no worktree envelopes: it already asks the host for
the signed scope of a worktree without a conversation. It now compares only the ids with the listed entry
and shows the host's names, so an entry may carry none ([ADR 0119](0119-remote-machine-composition.md)).

## Consequences

- A removed device can still open the names it could read before. Like session keys, a new key protects
  what is published later.
- Readable names no longer leave the machine (2026-12-28). A conversation is sent with an empty `title`
  and without workspace, repository or worktree labels; a worktree row and a draft carry ids only. This
  holds whatever the hosted service offers or answers: it has no switch that brings the names back. A
  client that cannot open the sealed copies shows no names.
- Refused conversation metadata is left out until a sign-in or a restart of the daemon, and the
  conversations then have no names on other devices.
- A new or renamed worktree can be without a sealed name for one heartbeat after a device is removed.
- The credential store is written when a key is made, wrapped, accepted or retired, not per heartbeat.

## Alternatives considered

- **A key per repository or worktree.** Every device can read the whole list, so more keys would protect
  nothing more and would multiply the envelopes.
- **Sealing the names to each device.** The list would grow with the number of devices on every heartbeat.
- **Reusing the key of a conversation.** A worktree without a conversation has none, and deleting the
  conversation would remove the key.
