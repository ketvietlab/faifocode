# ADR 0110: Report whether each provider can start a turn

Status: accepted (2026-11-10, #170).

## Context

FaifoCode learned that a provider could not work only after a turn had failed. It
then showed the provider's raw text. Settings → Providers showed only the CLI
version check (ADR 0015). The provider setup guide in the mock (#169) needs to
know, before a turn starts, whether each provider is installed, current and
signed in. It also needs the commands that fix each problem.

The constraints in #170:
- reading the state must start no turn and spend no quota;
- FaifoCode never runs install or login commands;
- FaifoCode never reads or stores provider credentials.

## Decision

Each provider in `provider.runtime_status` gets a `readiness` object:

- `state`, in this order of precedence:
  1. `missing` from the version check; Claude reports `runtime_missing`, because its
     SDK ships inside FaifoCode and a missing sidecar means a damaged install;
  2. `outdated` from the version check;
  3. a failure the provider reported: `signed_out`, `expired`, `key_rejected` or
     `limit_reached`;
  4. the sign-in probe: `ready` or `signed_out`;
  5. otherwise `unknown`.
- `since`: when the state began, in seconds since the epoch.
- `resets_at`: for `limit_reached` only.
- `message`: the provider's own text, kept verbatim.
- `account`: how the provider is signed in, such as an email or "API key". It is
  shown only on this Mac and never logged. `provider.runtime_status` remains a
  local-owner query.
- `install_command`, `login_command` and `update_command` for this platform.
- `api_key_storage`: `false`, for Claude only, when the engine cannot store an API
  key (every engine outside macOS in this release). The setup guides then offer no
  step or button that leads to the key settings. Absent means it can.
- `node_missing`: `true` when the CLI is missing, its install command uses npm and
  FaifoEngine finds no npm. Absent otherwise.

`provider.runtime_status {rediscover: true}` looks every CLI up again at once and keeps
every reported failure. The desktop polls with it while a typed install command has not
taken effect yet.

The sign-in probes:
- **Codex:** `account/read` with `refreshToken: false`. An account means `ready`.
  No account while `requiresOpenaiAuth` is set means `signed_out`. With no answer
  within 5 seconds, or on an error, the probe stays silent.
- **Cursor:** `CURSOR_API_KEY`, or `authInfo.email` in `~/.cursor/cli-config.json`.
  A missing file or a file without that field means `signed_out`; an unreadable
  file says nothing.
- **Claude:** no probe. Claude Code keeps its sign-in in the Keychain, which
  FaifoCode does not read. Instead, the sidecar's `provider.authentication` source is
  recorded when a query starts:
  - `none` changes nothing. It only says no API key was used, and a Claude
    subscription sign-in reports it too (ADR 0026), so treating it as
    `signed_out` marked working sessions as not signed in. A real sign-out
    reaches readiness through the turn's `auth_required` error instead;
  - any other source means `ready`.

  A source never clears an earlier `expired` or `key_rejected`. Only a turn that
  works clears them.

A reported `signed_out` ends as soon as a probe finds an account, since the user
signed in after it. Claude has no probe, so its `signed_out` lasts until the next
query reports an API key source or a turn works; the UI therefore never blocks sending on it.

Reported states persist in `provider-readiness.json` beside the journal. The file
is owner-only and keeps them across daemon restarts. A limit is dropped once
`resets_at` passes.

### Turn error codes

`runtime.error` carries a `code` when the error is about the provider rather
than the work:
- `auth_required` and `auth_expired`;
- `key_rejected`;
- `limit_reached`;
- `model_capacity` and `plan_blocked`;
- `provider_unavailable`.

A coded error also names the turn's `provider` and, when known, its `model`, so
its guide still names them after the conversation switches.

`message` stays verbatim.

- **Classification.** Structured fields decide first: Codex `codexErrorInfo`
  (`usageLimitExceeded`, `unauthorized`, `serverOverloaded`), kept as
  `provider_info`. The provider's text is the fallback.
- **Readiness.**
  - `auth_required`, `auth_expired`, `key_rejected` and `limit_reached` set the
    reported state.
  - A capacity or plan error concerns one model, so the provider stays ready.
  - A turn that completes clears any reported failure.
  - For a Codex limit, the reset comes from `account/rateLimits/read`: it is the
    reset of the window that is used up.
- **Notification.** Clients learn of the change from the coded `runtime.error`
  itself and read `provider.runtime_status` again.
- **Check again.** It sends `provider.runtime_status {recheck: true}`. That forgets
  what can be told again: a sign-out, which the probe checks, and a limit with no
  known reset, which nothing else would end. It then runs every probe again. An
  expired sign-in, a rejected key and a pending limit stay until a turn works or
  the credential changes. Saving or removing a Claude API key forgets Claude's
  failures. It also looks every CLI up again at once, so one installed a moment ago
  does not wait out the two-second discovery interval.
- **A CLI file that cannot be started** (a cut or failed download) is `missing`,
  with the reason in `message`. Only a file known to be broken (no program header)
  is told to be installed again; any other launch failure may pass, so `message`
  gives the system's reason and asks for Check again first. The entry's
  `start_failure` says which: `broken_file` or `launch`. The self-install card
  shows `message`, with installing again as its main step only for `broken_file`.
  - On Windows, `CreateProcess` on a `.exe` that is not a program opens its own
    "Unsupported 16-Bit Application" box on the calling thread and waits for an
    answer, which would stop the whole engine. FaifoEngine therefore adds
    `SEM_FAILCRITICALERRORS` to its error mode first thing, whatever it inherited,
    and its child processes inherit that.
  - The version check of Codex, Cursor, Copilot, Antigravity and Grok Build
    never starts a `.exe` that can be read and has no program header.
  - Those five report `missing` whenever their version check cannot be started
    at all. Such a result is not cached, and no turn or sign-in question starts
    from that file. When FaifoCode itself refuses the launch, such as a script
    wrapper path `cmd.exe` cannot take, `message` is that refusal.
  - The model lists of Codex and Grok Build wait for the check too.
    Antigravity's only looks at the program header. Cursor's and Copilot's can
    still try the file, which the error mode turns into an ordinary failure.
- **Classification.** Text is read only when Codex gave no other
  `codexErrorInfo`, and only for the provider's own sentence at the start of the
  message. "MCP server github: authentication required" is about the work, not
  the account.

### The setup guide in the desktop app

- `provider_setup::guide` (modules/ai) turns a runtime_status entry, or a coded
  `runtime.error` with its model, into the mock's guide: id, badge, tone, the
  provider's own words, numbered steps with the daemon's commands, and the
  primary action. Settings, the composer and the transcript share it.
- Settings → Providers shows the guide's badge and rows, then the guide card, for
  each provider that cannot start a turn. A capacity or plan error concerns one
  model and stays in the conversation.
- A command is copied, or typed into a terminal without Return. FaifoCode never
  runs it. The card's Check again sends `recheck: true` and always ends in a visible
  answer (below).
- In the Agent Workspace, a provider that cannot start a turn (not installed, too
  old, signed out, or Claude's runtime missing: the guide's `composer`) shows its
  guide above the composer, and the model button warns. The user can hide the
  guide; the model button shows it again.
- In Model & context, a provider with a guide keeps its tab even without models.
  A banner names the problem. Without models it says they appear once the
  provider is set up, and Apply stays off, since the draft still holds another
  provider's model. When the guide blocks and models are listed, it adds that a
  model can be chosen now and turns start once the provider is set up. Show setup steps
  closes the picker and opens the guide in a dialog with Check again; the dialog
  closes once the provider has no guide.
- A blocking guide holds the message in the composer. The message sends once a
  fresh read lists the same provider without a guide, and only if the same
  conversation's draft is unchanged. A stopped daemon or a guide that merely
  stops blocking does not send it, and editing the draft or opening another
  conversation lets it go. Claude's sign-out does not block, since only a Claude
  query reports a new sign-in. Cursor's sign-out does not block either: it is
  read from the CLI's config file, and an API key may live only in the user's
  shell.
- A coded `runtime.error` row keeps the provider's own words, the code and the
  failed turn's model, beside its own text. The
  failure that ended the latest turn shows the guide (`ProviderRuntimeStatus::
  turnGuide`, with the commands the daemon last reported) in place of the danger
  notice. It offers Retry when the turn can be resent; a sign-in guide offers it only
  after a check (below). Once a later turn starts
  (the user's or an agent's) or a newer coded failure follows, the row reads as
  a notice.
- A live coded error, and a completed turn while a guide is shown, read
  `provider.runtime_status` again; replayed history does not.

#### The self-install card

- Claude has the card only when its runtime_status entry carries `pair` with
  `source: "user"`, the pair the user installs; any other entry keeps the guide.
- Copilot, Antigravity and Grok Build can't say whether they are signed in until a
  turn uses them. A typed install that now works moves to the sign-in step; a typed
  update or newer version is ready.
- Check again on a card with nothing typed (Node.js, a remote machine, an update the
  user runs) says on the card what is still missing.

#### How Check again ends

The published state changes only when the daemon says something new, so it cannot
tell the card that a check is over. `ProviderRuntimeStatus::checked(ok, error)` does,
once, for a check the user asked for. The newest request answers for it: a refresh or
a second click that overtakes a check carries it, and an older answer is dropped.

- **Same problem.** The card shows the guide's `still` text, or names the problem
  that is still reported, and Check again stays usable.
- **Another problem.** The card changes to that problem's guide, steps and actions
  included; a turn's card also says which error ended the turn.
- **Nothing reported.** A guide above the composer or in the dialog closes. For
  Claude a toast says the sign-in is confirmed only by the next turn, since a recheck
  only forgets the reported sign-out. A turn's card becomes "Ready to try again" and
  offers Retry when the turn can be resent; otherwise it says to send the message
  again from the composer. Nothing is sent without that click.
- **No answer.** A refused call, a disconnect or a missing FaifoEngine shows
  "Couldn't check" with a fixed sentence, never the daemon's error text. The request
  has no client-side timeout and is replayed after a reconnect, so the card stops
  waiting after 15 seconds; an answer that arrives later still applies.

A check belongs to one agent: a card that changes to another, in the dialog or above
the composer, drops the answer, the failure and the wait of the one before.

### Follow-up (2026-11-11)

- Codex `account/updated` (sent after `codex login`, a logout or an account switch)
  forgets the sign-in, key or limit failure reported for Codex. The next read reports the
  probe's answer.
- The desktop reads `provider.runtime_status` again when the app becomes active while a
  guide is shown. Someone who fixed the provider in a terminal then sees it ready on
  their return, without a restart or Check again.
- Commands per system, checked on 2026-11-11 against each provider's documentation:
  - Claude Code: `curl -fsSL https://claude.ai/install.sh | bash` on macOS and Linux,
    `irm https://claude.ai/install.ps1 | iex` in Windows PowerShell. Sign-in is `claude`,
    then `/login`.
  - Codex: `npm install -g @openai/codex` and `codex login`. The API-key sign-in pipes the
    key on standard input: `printenv OPENAI_API_KEY | codex login --with-api-key`, or
    `$env:OPENAI_API_KEY | codex login --with-api-key` on Windows.
  - Cursor: `curl https://cursor.com/install -fsS | bash`, or
    `irm 'https://cursor.com/install?win32=true' | iex` on Windows. Then `agent login` and
    `agent update`.
- The guide says "this Mac" on macOS and "this computer" elsewhere.
- The limit title is "You've used your <provider> limit". The daemon does not know
  whether a weekly or a shorter window ran out, so the mock's "this week's" was dropped.

### Follow-up (2026-12-25): Windows

A CLI installed by following the guide on Windows could not be started from the app's
terminal or found by FaifoEngine (owner report, Codex through npm).

- **PATH.** At startup the desktop app and FaifoEngine append to their own PATH the folders
  the installers use: Git and Node.js under Program Files, `%APPDATA%\npm`,
  `%USERPROFILE%\.local\bin`, `%LOCALAPPDATA%\cursor-agent`, `%LOCALAPPDATA%\agy\bin`,
  WinGet's `Links` folder and its Copilot package folder. A folder is appended even when it
  does not exist yet, so a CLI installed later works in the same terminal and for Check again.
  The user's and the machine's PATH are never written.
- **Execution policy.** Windows PowerShell's default (`Restricted`) refuses the `.ps1` shim it
  prefers for a bare name. FaifoCode does not change the policy; on Windows the commands name
  the `.cmd` instead:
  - Codex: `npm.cmd install -g @openai/codex`, `codex.cmd login` (and
    `$env:OPENAI_API_KEY | codex.cmd login --with-api-key`),
    `npm.cmd install -g @openai/codex@latest`;
  - Cursor: `agent.cmd login`, `agent.cmd update`;
  - Copilot: `copilot.cmd login`, also while nothing is installed yet (the offered install is
    npm's); a real `copilot.exe` keeps `copilot login`.
  A real `.exe` keeps the bare name.
- **Antigravity** on Windows installs with
  `irm https://antigravity.google/cli/install.ps1 | iex`
  ([Google's instructions](https://antigravity.google/docs/getting-started?tab=cli#setup)).
  The installer takes no version on any system: the guide says it gets the latest release.
- Commands come from the daemon for its own system, so a remote Linux machine keeps the Unix
  commands.

### Follow-up (2026-12-25): the self-install card

FaifoCode does not download or update agents. For an agent the user installs, the card
(`install_guide::card`, modules/ai) replaces the guide when the agent is missing, too old,
signed out or unfinished, and when its version is newer than the tested one.

- It names the vendor and links its terms before the command. FaifoCode never accepts
  terms for the user.
- **Type in Terminal** types the daemon's command into the built-in terminal without
  Return. The card never carries a version or a command of its own.
- After typing, the card says to press Return and reads `rediscover` every 4 seconds, for
  10 minutes at most. When FaifoEngine finds the agent it moves on to sign-in, without a
  restart.
- A newer version works; the user keeps it or types the tested version's command.
- An expired sign-in, a rejected key and a limit keep the guide.

## Consequences

- Settings, the composer and the transcript can show the setup guide before a
  turn fails.
- Until Claude's first query, its sign-in state is `unknown`.
- Codex's probe starts the app server if it is not running; it starts no thread.

## Alternatives considered

- **Reading Claude Code's Keychain item.** This would mean touching provider
  credentials, which #170 forbids.
- **Running `codex login status` or `agent status`.** These are extra processes per
  query, and their output is free text that changes between versions.
