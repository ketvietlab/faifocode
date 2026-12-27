# Retired providers: the contract with remote clients

Cursor is not offered in this version
([ADR 2026-12-25](decisions/2026-12-25-grok-build-provider.md)). This is what a
paired phone sees. The shared example data is
`tests/fixtures/provider-retired-v1.json`; the engine's test reads the same
file.

## Refused commands

A command that would need a retired agent to run is refused before it has any
effect:

- `session.start_turn`, for an existing conversation or a new one, including one
  that asks for a new worktree
- `session.steer`
- `session.configuration.apply`
- `session.prepare`
- `team.create`, `team.member.add` and `team.provider.set`

No message is journaled, no turn starts, and no conversation or worktree is
made. Only the command's own audit entry and result are written.

The answer is the same over the relay and over a direct connection:

| Field | Value |
|---|---|
| `status` | `rejected` |
| `resultCode` | `provider_retired` |
| `ok` in the result | `false` |
| `error_code` | `provider_retired` |
| `error_message` | one English sentence or two, plain text, at most 300 characters |

The message differs between a conversation that already has history and a
request that would create something. Show it as it is; do not match on its
wording. `provider_retired` means nothing was done, so it is safe to treat the
command as not sent.

## Reading a retired conversation

A stored conversation keeps `adapter: cursor`, lists, opens and reads as before.
`session.configuration.read` succeeds with:

- `adapter`: `cursor`
- `models`: empty
- `agent_models`: the models of every agent this machine can use
- `adapter_refusal`: `error_code` and `error_message`, as above

The model list for a new conversation contains no retired agent. A message that
names another `provider` (with its `model` and `effort`) moves the conversation
to that agent, which takes over its history. Renaming, archiving and deleting
keep working.

A client shows any agent code it does not know by a fallback name instead of
failing the list.

## Grok Build in the first release

The agent code is `grok` and the name is "Grok Build". What a conversation on it
can do:

| Capability | First release |
|---|---|
| Steering a running turn | not available |
| Forking a conversation | not available; `session.fork` answers `unsupported_provider_operation`. Switching the agent within the same conversation still keeps its history |
| Images | available, not yet tried with a real account |
| Compacting the context | only when the running session announces the command |

A Grok conversation reaches a phone only once the hosted service says it takes
the code.
