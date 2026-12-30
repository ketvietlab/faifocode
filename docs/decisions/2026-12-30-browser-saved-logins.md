# ADR: The browser tools can keep a login and fill a secret the agent does not see

Status: accepted (2026-12-30). Amends ADR 0008 (no persistent browser state).

## Context

Every browser session starts from an empty profile and every turn end closes the sessions
(ADR 0013), so an end-to-end run signs in again each turn and the password passes through the
model's context.

## Decision

Sessions stay isolated and disposable. What may outlive one is explicit:

- `browser_save_login` writes the session's cookies and storage, limited to its allowed origins,
  to `logins/<name>.json` (mode 0600) in the browser's own state folder. A session created with
  `login` starts from it, again limited to its origins. A saved login expires after 7 days and
  `browser_forget_login` removes it.
- `secrets.json` in that folder is written by the user, must not be readable by others, and binds
  each value to one origin. `fill` with `secret` types it only into a password field of that
  origin. Tool results, logs and errors are cleared of filled values.

No tool returns cookies, storage or secret values.

## Security

This keeps credentials out of the model's context and transcripts. It is no boundary against a
process that reads the user's files, which an agent with shell access can do. A saved login is a
live session token on disk; use test accounts. The personal browser profile is still never used.

## Also

URLs keep UUID path segments for loopback origins and origins the host declared for development,
so record pages stay distinguishable there. Elsewhere they are still redacted.
