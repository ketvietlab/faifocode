# Grok Build replaces Cursor in the first public release

Status: proposed
Date: 2026-12-25

## Context

The first public release offers Claude, Codex, GitHub Copilot, Antigravity and
Grok Build (vendor: SpaceXSI). Cursor is not offered in it. Grok Build speaks
the Agent Client Protocol (ACP) with `grok agent stdio`, so it can run on the
engine that already drives Copilot.

### What was checked without an account

Version 1.0.116 of the npm package `@xai-official/grok` (Node 20 or newer), run
with an empty home directory. The package's install script was read before it
ran. Turn behaviour was driven against a local fake model API with a fake key.

| | macOS arm64 | Linux x86_64 | Windows x64 |
|---|---|---|---|
| `--version` starts `grok 1.0.116 (` | yes | yes | yes |
| Same `initialize` answer signed out | yes | yes | yes |
| `session/new` signed out fails with `-32000` | yes | yes | yes |
| Turns, permissions, resume against the fake API | yes | no | no |

On Windows the platform binary was run directly, without the npm launcher.

- `initialize` reports protocol 1, `loadSession`, image and embedded-context
  prompts, HTTP and SSE MCP, and `list`, `resume` and `close` sessions. Signed
  out, the only authentication method is `grok.com` and
  `_meta.defaultAuthMethodId` is null. It already lists the models and their
  reasoning efforts in `_meta.modelState`.
- `session/new` signed out returns `-32000 Authentication required`.
- With `XAI_API_KEY`, `defaultAuthMethodId` is `xai.api_key` and `session/new`
  works without an `authenticate` call. `authenticate` with `cached_token` and
  no token did not return within 40 seconds. The app never calls it.
- A permission request offers allow once, allow always, reject once and reject
  always. After a rejection the turn ends `cancelled`. `session/cancel` ends the
  turn the same way.
- Read-only tools and shell commands, `mkdir` and `touch` run without a request.
- `permission_mode = "always-approve"` in the user's `~/.grok/config.toml` lets
  `rm -rf` run without a request. `--permission-mode default` restores the
  request. The user's own allow rules still apply.
- Rate limit: retries, then `-32003`. Expired sign-in: `-32603` with
  `data.http_status` 401. Network errors retry up to 50 times.
- A stdio MCP server given to `session/new` is started. A session resumes with
  `session/load` after the process is killed. `load` replays the messages.

#### Repository configuration

Tried on macOS with 1.0.116 over ACP, against a throwaway repository that held
Grok, Claude and Cursor hooks, MCP servers, project instructions, rules and a
skill, each leaving a marker:

| Case | The repository's hooks, MCP servers and instructions |
|---|---|
| Folder not trusted (the default) | none ran or reached the model; no prompt, no error |
| Same repository with `--trust` | all ran and reached the model |
| A new worktree of a repository already trusted | all ran and reached the model |
| `[folder_trust] enabled = false` in the user's config | all ran and reached the model |
| The same, with `GROK_FOLDER_TRUST=1` in the environment | none |

A hook in the user's own `~/.claude/settings.json` ran in an untrusted folder.
Linux, Windows and the unified line were not tried.

The vendor also ships a second line, "unified" (2.0.25 checked on macOS, the
downloaded binary only; its install script was not run). It prints
`grok 2.0.25 (…, public 1.0.116) [unified]`, keeps a local agent host under
`~/.grok`, and names some tools differently. With `--permission-mode default`
its permission behaviour matched 1.0.116.

### What only a real account can show

Sign-in by browser and by device code; `defaultAuthMethodId` for a cached token;
the model catalogue of a real plan and whether changing model or effort takes
effect; a real turn, its usage figures, limits and error texts; `/compact`;
image input. The account owner also has to accept the vendor's terms. Nothing in
this list is claimed as tested.

## Decision

### Install and version

The provider code is `grok`, the name "Grok Build". Setup offers one command per
system, pinned to the tested version:

| System | Install | Update |
|---|---|---|
| macOS, Linux | `npm install -g @xai-official/grok@1.0.116` | the same command with the new tested version |
| Windows | `npm.cmd install -g @xai-official/grok@1.0.116` | the same |

The npm package provides `grok` and never takes the `agent` command. The
vendor's site recommends the unified installer instead; it also replaces `agent`
and may link `cursor-agent`, which would break a Cursor install, so the app does
not offer it. The vendor's WinGet package and other installers are not offered
until tested.

An installed unified build is used as it is. Versions are compared on the public
number (`public X.Y.Z` for unified), and its update hint is `grok update`.
Minimum and tested version are both 1.0.116 in the compatibility manifest. A
newer version is reported as newer and still runs.

The app looks for `--grok`, then `FAIFOCODE_GROK`, then `grok` on `PATH` and in
the vendor's install folders. It never calls `agent`. Other programs are also
called `grok`: a candidate counts only if `--version` begins `grok X.Y.Z (`.
Anything else is reported as "not Grok Build", with the path, and is not run
again for a turn.

The sign-in command is `grok login` on the engine's own machine and
`grok login --device-auth` for a remote one. `XAI_API_KEY` in the engine's
environment also works. The app does not read `~/.grok/auth.json`. Signed in
means `defaultAuthMethodId` is not null. If it is not null and `session/new`
still answers `-32000`, the app calls `authenticate` once with that method,
under a short time limit, and tries the session once more; the vendor documents
this call and no real cached token has been tried. A second `-32000` means
signed out.

### Adapter

Reused from the ACP engine: process and session lifecycle, streaming, tool
items, strict one-time permissions, cancel, resume, MCP servers (which carry the
team tools) and the handoff between providers.

Specific to Grok (`GrokCli`, `GrokAdapter`):

- launch `grok --no-auto-update --permission-mode default agent stdio` with
  `GROK_FOLDER_TRUST=1`;
- strict permissions; under full access the host answers each request once; no
  `session/set_mode` (the unified `default`, `plan` and `ask` modes are not
  access levels);
- model catalogue from `initialize` `_meta.modelState`, falling back to one
  "Grok Build default" row (a `session/new` would leave an empty session in the
  user's history); reasoning effort through `session/set_config_option`;
- error codes above mapped to sign-in, limit and provider errors; retry state is
  shown and can be cancelled; `_x.ai/*` notifications are otherwise ignored;
- stopping ends the whole process tree, including the child the npm launcher
  starts on Windows.

Grok also reads the user's own Claude, Cursor and Codex MCP servers, hooks and
skills. The app leaves that default alone and says so in the documentation.

What a repository brings is left to Grok's folder trust. The app never passes
`--trust` and never writes the trust store, so an unfamiliar repository supplies
nothing. It sets `GROK_FOLDER_TRUST=1`, which keeps that true for a user who
turned folder trust off; the cost is that such a user has to trust a folder in
Grok before its hooks run here. Trust is per repository, not per content: once
the user has trusted one, a reviewer in any of its worktrees loads the
instructions and hooks of the branch under review.

In the first release: create, resume, stream, stop, permissions, tools, images,
model and effort, compaction if a real turn confirms it, teams.

Not in the first release, and said in the interface where the user would look
for it: steering a running turn, forking a conversation, rename in the vendor's
history, plan and ask modes, account usage and limits, sandbox profiles, audio.

Only Codex and Claude conversations can be forked. For Grok the desktop does not
offer the action and the daemon answers `session.fork` with
`unsupported_provider_operation`. The handoff does not fork: it applies when the
agent is switched within one conversation, which keeps its history.

There is no read-only access level, because `mkdir` and `touch` run without a
request and `--sandbox read-only` is unverified. A Grok team reviewer can review
only with Full access, like Antigravity today, and the access picker says why.

### Errors

| Situation | How it is detected | What the user sees | Next step |
|---|---|---|---|
| Not installed | no candidate | Grok Build is not installed | install command; Node 20 or newer |
| Another `grok` | `--version` form | the program at that path is not Grok Build | install, or point `--grok` at the right one |
| Not signed in | null `defaultAuthMethodId`, `-32000`, HTTP 401 | sign-in needed; the message is kept | the login command for that machine |
| Too old | public version below minimum | update needed, with both versions | update command |
| Updated itself | version changes between probes | newer than tested | continues; `--no-auto-update` is always passed |
| Process dies during a turn | exit or closed pipe | the turn fails; partial output stays | send again; the session is loaded again |
| Permission refused | reject once | the tool is marked refused; the turn ends as interrupted | send the next instruction |
| Limit reached | `-32003` | limit reached | wait, or switch provider |
| Network failure | retry state | retrying | wait or stop |
| `initialize` or session start hangs | request timeout | the Grok Build request timed out | retry; check the version |

### Retiring Cursor

Cursor is not offered in the first release. Its code is not removed: the
decision does not say it is gone for good. Nothing is deleted from the user's
side: conversations, teams, settings and Cursor's own files stay.

- One record lists retired providers. It is not a user setting. Every place
  below reads it.
- Cursor leaves the provider pickers, Settings, setup guides, the runtime status
  list and the team dialogs.
- The engine does not look for or run the Cursor CLI.
- Stored `cursor` conversations and teams list, open and read as before, under
  the name "Cursor". Their transcript comes from the engine's journal, not from
  the CLI.
- Where a message would be sent, a notice says "Cursor is no longer supported in
  this version. Choose another agent to continue; this conversation's history
  goes with it." The composer's picker moves it through the existing handoff; a
  team uses `team.provider.set`.
- The engine refuses a new Cursor turn, conversation or team member with the
  code `provider_retired` and the same sentence, so an older app shows the
  reason. Queued messages are kept, not sent.
- Renaming, archiving and deleting an old conversation keep working. Deleting it
  leaves Cursor's own session files alone.
- `CursorAdapter` and its tests stay and keep passing.

### Older and newer parts

- New app, older engine: Grok Build is not listed; a `grok` request is refused
  as `provider_unavailable`. The app asks for a FaifoEngine update.
- Older app, new engine: it ignores the unknown status entry. A `grok`
  conversation made elsewhere shows the fallback name "Grok".
- Phone apps (maintained outside this repository) must add the code `grok`, the
  name "Grok Build", treat `cursor` as retired (read, no new conversation) and
  show any unknown code by a fallback name instead of failing the list. What
  released phone apps do with an unknown code has not been checked.
- Cloud projection: the engine reports the real codes `copilot`, `antigravity`
  and `grok` only while the hosted service says it accepts them. Until then it
  leaves Copilot and Grok conversations out, keeps Antigravity as before, and
  sends nothing under another provider's code, because one refused code could
  fail a whole status update. Phones do not see Grok conversations until then.

## Consequences

- Cursor users have to move their conversations to another agent. The Cursor
  code stays in the tree, unused by the shipped app, until a later decision.
- The pinned version has to be raised by testing a new one; the vendor releases
  often.
- npm 11.16 warns that this package's install script is not yet approved, and a
  later npm may skip such scripts. The pinned version ran the same on Linux when
  installed with `--ignore-scripts`.
- Grok Build cannot be released as verified until the account items above have
  been run by the account owner.

## Alternatives

- Offer the vendor's recommended unified installer: rejected, it takes over
  `agent` and `cursor-agent`.
- Delete the Cursor adapter now: rejected, bringing it back would mean writing
  it again.
- Let the user switch Cursor back on with a setting: rejected, the release does
  not support it.
- Headless mode (`grok -p`) instead of ACP: rejected, it has no permission
  round trip.
