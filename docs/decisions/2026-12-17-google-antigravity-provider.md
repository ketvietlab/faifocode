# Google Antigravity runs through its own ACP server

Extends [ADR 0120](0120-github-copilot-acp-provider.md) to a fifth provider,
`antigravity`.

Google's Antigravity CLI (`agy`) ships an ACP server, `agy acp`, which Google
names as a supported way for a third-party interface to drive it. The daemon
starts that command, unmodified, through the shared ACP engine
(`AntigravityAdapter`). FaifoCode does not bundle or download the CLI.

Sign-in, entitlements and quota stay with the CLI. The user signs in with
`agy login` on the machine that runs the daemon; FaifoCode never reads the
CLI's credential files, never calls ACP `authenticate`, and never forwards a
token or model call anywhere else. Antigravity's terms forbid taking its OAuth
tokens or entitlements outside its runtime, sharing them between users, and
using it as a raw model proxy; driving the CLI over ACP is the permitted path.
Every daemon uses its own user's sign-in.

Models come from `agy models`, which lists effort variants of one family
(`<family>-low` … `-xhigh`). The catalog shows the family once with those
efforts. A turn selects them with the session's `model` and `thought_level`
config options before its prompt, and a model the session does not offer
fails the turn before anything is sent.

Antigravity's ACP modes are `default`, `accept-edits`, `auto` and `plan`. Its
`plan` mode still edits, so Antigravity offers no read-only profile, cannot
run a verified cleanup child, and cannot retry a read-only message. Ask for
permission maps to `default`; Full access maps to `auto`, and FaifoCode
approves what Antigravity still asks about. As a reviewer it is treated like
Cursor: it reviews only with Full access, and the daemon checks the reviewed
branch after each review turn.

`agy usage --json` reports, for each model group, a 5-hour and a weekly limit
as a remaining fraction and a reset time, without using quota. The adapter
reads it around each turn and reports the rows as the session's plan limits.

The relay's provider list is owned by the hosted service; until it accepts
`antigravity`, the phone sees those conversations under the historical
default provider.
