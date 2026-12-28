# The agent's browser is a tab the user can watch and use

Status: proposed
Date: 2026-12-28

Changes [ADR 0011](0011-browser-tools-for-all-providers.md) in one point: from step 2, the daemon
and not the provider owns the browser. Its origin policy, settings and approval rules stay. The
limits below are design choices, not measurements, unless a line says "measured".

## Context

An agent opens pages with the `faifocode_browser` tools. The user sees screenshots in the
transcript, but not the page. They cannot watch a flow, correct it, or sign in for the agent.

What the code does today:

- **The browser is headless and belongs to the provider.** Each provider starts an MCP worker from
  `apps/browser`. The worker launches Chrome, Edge or Chrome for Testing without a window, with a
  temporary profile.
- **A page ends with its turn.** Claude closes its MCP workers with each query. For Codex the daemon
  calls `browser_close_all_sessions` when the turn ends (`SessionHostBrowser.cpp`). ACP agents are
  told through a turn-end file. A user who signed in would lose the sign-in minutes later.
- **Work on a page is queued.** `BrowserService.withPage` runs one state-changing operation at a
  time. A node action names the snapshot it was chosen from and fails with `STALE_SNAPSHOT` when
  that is no longer the latest one.
- **Dialogs are dismissed**, downloads are refused, and values of password, one-time-code and card
  fields are redacted from observations.
- **The desktop has a place for it.** Files, diffs, terminals and reports open as tabs beside the
  conversation (`ensureAgentDetailTabs`).
- **The daemon already carries live content to one client.** `pty/1` sends numbered output with
  acknowledgements, never through the journal
  ([decision](2026-12-22-linux-machine-terminal.md)).

**Measured** with a throwaway script that used Chromium's screencast (`Page.startScreencast`, JPEG
quality 70, 1440×900) on an Apple M6 Mac, with Chromium 153 as headless shell and as Chrome for
Testing:

| What | Result |
| --- | --- |
| From a typed key to the frame that shows it | 15 to 27 ms (median of each run), 48 ms at most |
| Frames from a page at rest, in 3 seconds | 0 |
| Size of a frame | About 112 to 121 KiB |
| Scrolling | About 33 frames a second |
| A page that animates all the time | About 58 frames a second, 6.4 MiB/s |
| Vietnamese input composed through `Input.imeSetComposition` | Correct text |
| An open `<select>` list or date picker | **Not in the picture** |
| Frame size with `deviceScaleFactor: 2` | Still 1440×900 |

Not measured: the daemon, Qt drawing, installed Chrome or Edge, Windows and Linux.

## Decision

### 1. Show pictures of the browser the tools drive

The tab shows the screencast of the same page the agent works on. The browser stays headless and on
the daemon's side. The desktop does not embed a browser engine.

This keeps one browser for every case: the desktop closed, a Linux host without a screen, and later
the phone. Embedding is compared under "Alternatives considered".

### 2. Four steps, each useful alone

| Step | The user gets | Needs |
| --- | --- | --- |
| 1. Watch | A tab with the live page, the agent's pointer and Stop | A channel from the worker to the daemon and from there to the desktop |
| 2. Keep | Pages that stay after the turn | The daemon starts the browser and closes it |
| 3. Act | Clicking, typing and signing in | Step 2; one input order for the user and the agent |
| 4. Elsewhere | A Linux machine's window, then the phone | Bandwidth measurements; the phone needs its own ADR |

Step 3 depends on step 2 for two reasons. A sign-in is worthless on a page that ends with the turn.
And what the user types must go only to a process the daemon started, never to one that a provider
started.

Each step has its own feature in `daemon.hello`: `browser_tab.view/1`, `browser_tab.keep/1` and
`browser_tab.input/1`. A client that lacks one, or a daemon that does, shows the tab without it. The
daemon's operations are named `browser_tab.*`, so they are not confused with the worker's own
`browser.v0` methods.

### 3. Step 1: watch

**The channel.** The daemon gives the worker its socket and a random token for the conversation, as
it does for `faifocode_agents`. The worker connects at its first browser session, not at its start,
because most conversations never open a browser. It reports pages and sends frames. Without a token
(standalone use, CI) the worker behaves as today.

**Frames.** The latest picture is enough, so frames may be skipped.

- The screencast runs only while a visible tab watches the page. A page nobody watches costs one
  registration and small state messages.
- The desktop asks for the next frame after it has drawn the last one. The worker keeps only the
  newest frame. No queue grows for a slow client.
- The first frame after a pause is sent at once. Sustained motion is cut to 20 frames a second.
- Frames are events for the watching connection only. They are never broadcast or journaled.
- Frames wait while the connection has much unsent data, as terminal output does, so a frame never
  makes the daemon drop its client.

**The tab.**

- There is one tab for each conversation. It follows the page the agent used last, until the user
  picks another from its page list.
- The tab appears when the agent opens a page. It does not take the focus, and it does not open a
  pane that the user has hidden. "Show Browser" on the transcript's browser row does.
- The picture is scaled to fit. The tab never resizes the page, because the agent's viewport is part
  of its visual comparisons.
- The agent's pointer is drawn over the picture, with the name of the action ("Click", "Type"),
  never the typed text. The agent does not wait for its movement.
- When the page closes, the tab keeps the last picture, dimmed, and says why the page closed.
- It is built from Két kit widgets and tokens, and mocked in light and dark before it is built.

**Stop** in the tab stops the turn, like Stop in the conversation. The daemon also tells the worker:
operations in progress end with `TURN_STOPPED` and no new press starts, but a button or key that is
down is still released.

### 4. Step 2: the daemon owns the browser

**Who runs what.** The daemon starts one browser host for a conversation at its first browser
session. It is the same code: `BrowserService` behind the JSON-RPC over stdio that
`apps/browser/src/cli.mjs` speaks today. The provider's MCP worker keeps the tools, their schemas and
the untrusted-content marker, and passes `browser.v0` calls through the daemon to the host. It is
still an external process, never linked.

- An answer too large for one daemon frame goes through a file in the artifacts directory, where the
  worker already reads images.
- If a worker has a token but cannot reach the daemon, it answers `BROWSER_UNAVAILABLE`. It does not
  start a browser of its own.
- If the host exits, its pages are gone and the tab says so. The next call starts a new host.

**What stays after the turn.** The unit is the browser session, because its pages share cookies.

| Session | When the turn ends |
| --- | --- |
| Only the agent used it | Closed, as today |
| The agent handed it over with `browser_hand_over` | Kept |
| The user pressed Keep, stopped the turn from the tab or, from step 3, acted in it | Kept |

`browser_hand_over` takes the session, a reason (`sign_in`, `captcha`, `result` or `other`) and one
line for the user. For the first two the agent also ends its turn as "Waiting for you"
([ADR 0112](0112-waiting-for-you-state.md)).

**What ends a kept session:** the user closes it; the conversation is archived or deleted; nobody
watched or used it for 2 hours; the browser settings change; the daemon stops; or a limit in section
8 needs its place. The tab then offers to open the address again, without the sign-in.

- Only the same conversation can use a kept session. Its next turn is told which ones exist. Team
  members and child agents have their own conversations, so they get none of it.
- The agent's captures are still deleted when the turn ends (ADR 0023).
- A kept session does not block a daemon update. A session that is paused for a sign-in (section 5)
  does, with `daemon_busy`, as an open terminal does.
- The rule that agents close every session they create stays, with one exception: a session handed
  to the user. `AGENTS.md`, the browser skill and the host instructions change in the same step.
- An agent's close call does not end a session that the user kept or acted in. It answers that the
  user has the session, which counts as closed for that rule.

### 5. Step 3: the user acts in the page

**No take-over button.** The user clicks and types at any time, also while the agent works. Waiting
for control would add a step to every small correction. Three rules make this safe:

1. **One input order for each page.** A user's event waits for at most the press or key stroke in
   progress. It does not wait for the agent's observation, settle time or remaining batch steps, so
   input needs its own order below today's `withPage` queue.
2. **The agent never acts on a page it has not seen.** A press, key, paste or navigation by the user
   makes the agent's snapshot stale. The rest of a batch is skipped, and every action, navigation
   included, fails with `USER_ACTED` until the agent has observed the page again. Moving the pointer
   and scrolling do not count.
3. **The agent is told.** Its next answer for that page says that the user clicked, typed or
   navigated, and gives the current address. It never says what was typed.

Because the user's events arrive as messages of their own, the host knows exactly who did what.

**Input is typed messages.** They are pointer, wheel, key, text, composition, back, forward, reload
and address. The host turns them into browser input. The desktop cannot send a script or a raw
debugging command. When the connection ends or the tab is hidden, the host releases every button and
key the user held.

**What the picture lacks, the desktop draws.** For a focused `<select>`, date, time or colour field
the host sends its options or its type and value. The desktop shows its own menu and sends the choice
back. Without this, such a field looks dead.

**Dialogs.** One that follows a user's act is shown in the tab and answered there. One that follows
the agent's act is dismissed, as today.

**Pause for a sign-in.** The agent is paused when the user focuses a password, one-time-code or card
field, when the user presses Pause, or when the agent handed the session over for a sign-in or a
captcha.

- While paused, every call of the agent on that session fails at once with `USER_IN_CONTROL`:
  actions, observations, captures, logs, network entries and requests. The whole session is paused,
  because its pages share the sign-in.
- Only the user ends it, with "Let the agent continue". If a secret field still has a value, the tab
  asks for confirmation first.
- What the page logged or requested during the pause is dropped, and older snapshots are stale.
- Before the first continue after a sign-in, the tab says that the agent can now act on that site as
  the signed-in user, until the session closes. That includes `browser_session_request`, which
  sends the session's cookies.

**Not in this step:** choosing files to upload, downloads, passkeys of this computer, and keeping a
sign-in beyond its session.

### 6. Step 4: other machines and the phone

- **A Linux machine's window** speaks the same operations over its forwarded socket. The tab stays
  hidden there until the bandwidth is measured over SSH and a lower limit is chosen.
- **The phone** needs its own ADR, for watching and separately for input. Pages show more than a
  shared terminal does, and pairing trusts the hosted service at one point
  ([decision](2026-12-22-terminal-phone-watch.md)). Until then nothing of `browser_tab.*` leaves the
  machine.

### 7. Access and trust

- **Only the owner's local socket.** `browser_tab.*` needs a connection that authenticated with the
  local token. Agent tokens, browser tokens, Control v2 and peer connections get `forbidden`. An
  agent therefore cannot use its tools to act as the user. A program that can read the local token
  can, and that token already allows starting agents.
- **A browser token covers one conversation.** A provider's process may read it. In step 1 it allows
  registering pages and sending frames, so the worst it can do is draw a false page in its own
  conversation's tab, which takes no input yet. From step 2 it only forwards browser calls. Pages and
  frames then come from the host the daemon started, so nobody can type into a false page.
- **The pause limits the browser tools, not the account.** An agent that may run any command as this
  user could still read the browser's files or memory. The sandbox and permission mode of the
  conversation decide that, as they do today.
- **The origin policy applies to the user too.** An address typed in the tab passes the same check
  and the same proxy. A refused address links to Settings → Browser. The tab cannot widen the policy.
- **Nothing is stored.** Frames, titles, addresses and typed text are never journaled, logged,
  uploaded or put in a notification. The last picture stays in memory until its tab closes.
- **Page text is untrusted.** Titles are plain text of at most 256 characters, without control
  characters or bidirectional overrides. The tab shows the origin apart from the title.
- **The browser is no weaker.** Its sandbox stays on, its profile stays temporary, and no debugging
  port is opened.

### 8. Limits

| What | Limit |
| --- | --- |
| Frames for a watched page | 20 a second, and one not yet drawn by the client |
| Frame size | 512 KiB before base64, so it fits one 1 MiB daemon frame; above that, lower quality, then skipped |
| Connections that watch one page | 2 |
| Kept sessions | 2 for each conversation, 6 for each daemon; the one unused longest and not watched closes first |
| Kept with nobody watching or using it | 2 hours |
| Text in one input message | 64 KiB |

At 20 frames a second, a page that animates all the time costs about 3 MiB/s on the local socket,
from the measured frame size and with base64.

### 9. How it is checked

No test needs provider quota: they use fake providers and local pages.

- **Step 1.** Frames reach only the watching connection and never the journal or the log. A page that
  nobody watches starts no screencast. A slow client gets fewer, newer frames. Stop releases a held
  button. CPU of the daemon, the desktop and the browser is measured with a page at rest, scrolling
  and animating, before the step merges.
- **Step 2.** Each row of the table in section 4 and each way a kept session ends. No browser process
  or temporary profile is left after the daemon stops or is killed. Another conversation cannot use
  the session.
- **Step 3.** The three rules, with an agent batch and user input at the same time. Each agent call
  is refused during a pause, and typed text appears in no answer, log or journal. Vietnamese
  composition, a `<select>`, a date field and a dialog. A lost connection with a button held.
- **All steps.** macOS, Windows and Linux, with installed Chrome and with Chrome for Testing.

## Consequences

- The user can follow what an agent does in a page, correct it, and sign in for it.
- A browser started by the daemon lives in the daemon's service. Kept pages use memory after the
  turn, which is why the number is small.
- The daemon gains a relay for browser calls and a process to supervise. The turn-end file and the
  Codex clean-up call are no longer needed.
- After a sign-in, an agent can act as the user on that site. The pause protects the password, not
  the account.
- A user who keeps clicking makes the agent observe again each time.
- Text looks softer than in a real browser window on a high-density screen, because frames stay at
  the page's CSS size.
- Sites that need a passkey, or that refuse a headless browser, cannot be signed in to here.

## To settle while building

1. **Codex and the token (step 1).** Codex gets its browser server for the whole process, which
   several conversations can share, and `faifocode_agents` for each thread. Whether a thread's configuration can add the token to the
   process-wide server entry is not verified. If it cannot, the whole entry moves to the thread.
2. **Sharpness (step 1).** Whether one still picture at the screen's scale, taken after the page
   comes to rest, looks better without disturbing the page.
3. **Copy and paste, and file choosers (step 3).** Neither is proven in a headless browser yet.

## Alternatives considered

- **Embed a live Chromium view in the desktop (Qt WebEngine or CEF) and let the agent drive it.**
  Native input, menus and passkeys, sharp text and no frames. But the page then belongs to the
  desktop: it ends with the app, and does not exist on a Linux host or for a turn that runs while the
  app is closed. On macOS, Atlas uses the system WebKit, which lacks Chromium's debugging protocol,
  so macOS and Windows packages would gain Qt WebEngine: its core framework is 344 MB on disk in
  Homebrew's build, and it adds Chromium's licence set (`docs/licensing.md`). Agents without the
  desktop would still need the headless browser, so there would be two. Worth another look if
  passkeys or sharpness turn out to block real use.
- **Show the browser's own window.** No frames, but it is not a tab, it takes the focus, and a
  headless host has no screen for it.
- **An exclusive "take control" and "hand back".** Simple to explain, but every small correction
  takes two extra clicks and the agent stands still. Stale snapshots give the same safety. The
  exclusive form remains for sign-ins.
- **Keep pages by keeping the provider's worker alive.** Claude ends its workers with each query, and
  each provider would need its own rule.
- **Take a screenshot every second.** Less code, but it costs the same at rest as in motion and is
  too slow for typing.
- **A video stream.** Less bandwidth in motion, which a local socket does not need, and an encoder and
  decoder to ship. It is an option for step 4.
