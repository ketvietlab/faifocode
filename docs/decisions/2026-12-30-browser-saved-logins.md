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

### HTTP Basic Auth for Chromium sessions

The host may add a `type: "http-basic"` secret with an `origin`, `username`, and
`password` to the same private file. Session creation takes its alias. Form
passwords still use `value`; the two entry types are distinct. Basic entries
require an exact, allowed HTTPS origin. HTTP is allowed for loopback tests and
the origin proxy checks that the connection address is also loopback.

Chromium answers a Basic server challenge. The worker fences the challenge
source, authentication scheme and origin before the pinned Playwright adapter
can supply credentials. Chromium can reuse the resulting auth cache within the
context and origin. All connections still pass through the existing proxy.
Credentials are never used for proxy authentication. `browser.session.request`
shares the cookie jar without using the alias. The worker keeps credentials
and their reply redactor in memory for the context's lifetime and rejects Basic
sessions when raw Playwright or HTTP debug tracing is enabled.

Tool replies, logs and network diagnostics omit credentials and redact known
credential text if the page echoes it. Saved logins serialize cookies and web
storage, exclude Chromium's auth cache and refuse recognized credential
echoes. Screenshot and live-preview capture are disabled for Basic sessions
because server-controlled pixels can contain arbitrary representations of a
reflected credential. The authenticated origin receives the credentials and
must be trusted, including with the authenticated content it serves.

## Also

URLs keep UUID path segments for loopback origins and origins the host declared for development,
so record pages stay distinguishable there. Elsewhere they are still redacted.
