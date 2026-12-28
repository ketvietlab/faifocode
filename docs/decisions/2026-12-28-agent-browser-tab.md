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
started. Step 1 takes no input, so it can be accepted and built while step 3 is still discussed.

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

- A session that is paused (section 5) or watched never loses its place to another one. When such
  sessions hold every place, the next one is not kept: `browser_hand_over` fails with
  `LIMIT_REACHED`, and the tab says that the page will close with the turn.
- The 2 hours apply to a paused session too, so a sign-in that nobody watches any more cannot block
  updates for ever.
- If a session ends before the user has finished with it, the conversation still says "Waiting for
  you", because the agent's question is still open. It clears as it does today: with the user's
  message, a new turn or Mark as done. Opening the address again starts a new session, paused for the
  same reason. The next turn is told that the old session is gone.

**Rules around a kept session:**

- Only the same conversation can use a kept session. Its next turn is told which ones exist. Team
  members and child agents have their own conversations, so they get none of it.
- The agent's captures are still deleted when the turn ends (ADR 0023).
- A kept session does not block a daemon update. A paused one does, with `daemon_busy`, as an open
  terminal does.
- The rule that agents close every session they create stays, with one exception: a session handed
  to the user. `AGENTS.md`, the browser skill and the host instructions change in the same step.
- An agent's close call does not end a session that the user kept or acted in. It answers that the
  user has the session, which counts as closed for that rule.

### 5. Step 3: the user acts in the page

**No take-over button.** The user clicks and types at any time, also while the agent works. Waiting
for control would add a step to every small correction. But each side can then act on an old view of
the page, so the host checks both.

**The agent's side:**

1. **One input order for each page.** A user's event waits for at most the press or key stroke in
   progress. It does not wait for the agent's observation, settle time or remaining batch steps, so
   input needs its own order below today's `withPage` queue.
2. **The agent never acts on a page it has not seen.** A press, key, paste or navigation by the user
   makes the agent's snapshot stale. The rest of a batch is skipped, and every action, navigation
   included, fails with `USER_ACTED` until the agent has observed the page again. An observation that
   began before the user's act does not count. Moving the pointer and scrolling change nothing here.
3. **The agent is told.** Its next answer for that page says that the user clicked, typed or
   navigated, and gives the current address. That notice does not say what was typed. The page may
   still show it (section 7).

Because the user's events arrive as messages of their own, the host knows exactly who did what.

**The user's side.** The picture is always a little old. The user sees "Edit", the agent navigates,
and the press would land on "Delete". So a press names what the user saw: the page, the document
revision, the point, and the number of the frame the desktop had **painted**, not the last one it
received. The host passes the press on only if every check holds:

| Check | What it catches |
| --- | --- |
| The page and its document revision are those of the painted frame | A navigation, a reload, another page |
| The painted frame was made after the agent's last action on the page | An action whose result is not in the picture yet. The host makes a frame after each action, changed or not |
| The element under the point is the one noted for the painted frame: same node, tag, role, name and box | Scrolling, a dialog that opened, content that moved or was drawn again |
| If no element was noted, or it does not tell what is drawn (a canvas, a video, an embedded frame the host cannot look into): no newer picture exists | Any other change |

- The host notes the element under the user's pointer with each frame and when the pointer moves. It
  keeps these notes only for frames that the desktop may still show.
- A picture that the host skipped, for its rate or its size, counts as newer.
- When a check fails, neither the press nor its release reaches the page. The host sends a new frame
  at once and the tab says "The page changed. Press again."
- **Keys, text and paste** have no point. They name the focused element that the host last reported.
  If the focus has moved for a reason other than the user's own press or key, the host drops them
  until the user presses again. Fields that move the focus on in answer to a key, such as the boxes
  of a one-time code, count as the user's own.
- A choice in a menu and an answer to a dialog name the field or the dialog they were drawn for.
- The release of an accepted press is never refused. Pointer moves and the wheel are not checked.

This is less than exclusive control gives. The page can still change by itself between the check and
the press, as it can in any browser window.

**Input is typed messages.** They are pointer, wheel, key, text, composition, back, forward, reload
and address. The host turns them into browser input. The desktop cannot send a script or a raw
debugging command. When the connection ends or the tab is hidden, the host releases every button and
key the user held.

**What the picture lacks, the desktop draws.** For a focused `<select>`, date, time or colour field
the host sends its options or its type and value. The desktop shows its own menu and sends the choice
back. Without this, such a field looks dead.

**Dialogs.** One that follows a user's act is shown in the tab and answered there. One that follows
the agent's act is dismissed, as today.

**Pause for a sign-in.** The agent is paused when the user goes to a password, one-time-code or card
field, when the user presses Pause, or when the agent handed the session over for a sign-in or a
captcha. The whole session is paused, because its pages share the sign-in. The host knows only the
fields that the page marks as one of these kinds, so the Pause button is there for the others.

**When a pause takes effect.** The host sets it for all pages of the session at one moment. It does so
before it passes on the press that would focus such a field, and it looks at the focused element
before each key. So no key of the user reaches such a field while the agent still has access.

**What happens to work in flight.** Each session has an access revision that only grows, and a pause
raises it. Every call of the agent takes the revision when it arrives. The host compares it before
the call runs and again before anything of its result is published. This covers calls outside the page
queue too: waits, requests, logs and network entries.

- A call that is still queued, on any page, does not run. An input action stops after the press in
  progress, which is released.
- A call that ends after the pause answers `USER_IN_CONTROL`. Its answer and its snapshot are
  discarded. A capture is written to disk only after the second check, not before it as today, so no
  file is left.
- A `browser_session_request` in progress is aborted. The site may already have received it.
- Continuing does not lower the revision, so a call from before the pause cannot come back later.
- What was answered before the pause cannot be taken back.

**While paused,** every call of the agent on that session fails at once with `USER_IN_CONTROL`. What
the page logs or requests during that time is dropped, and older snapshots are stale.

**"Let the agent continue"** is the only end of a pause, and only the user can press it.

- After a sign-in, the tab first says what it allows: the agent can read what is still on the page
  and act on that site as the signed-in user, until the session closes. That includes
  `browser_session_request`, which sends the session's cookies. If a secret field still has a value,
  the tab asks for confirmation.
- **A turn is still running:** the agent gets its access back, and nothing else happens.
- **The turn has ended,** as after a hand-over: the button reads "Continue with the agent". One daemon
  operation ends the pause and sends the user's message "I am done in the browser. Continue.", which
  is shown in the conversation. That starts a turn and clears "Waiting for you" by the usual rule. If
  the turn cannot start, the session stays paused.
- A user who writes their own message instead starts a turn, but the session stays paused and the
  agent is told so.

**Not in this step:** choosing files to upload, downloads, passkeys of this computer, and keeping a
sign-in beyond its session.

### 6. Step 4: other machines and the phone

- **A Linux machine's window over SSH** speaks the same operations. Its connection reaches the
  daemon's local socket with the local token, so the daemon cannot tell it from a local one and
  accepts it, as it does for terminals. The gate is therefore in the desktop: a machine's window does
  not show the tab until the bandwidth is measured over SSH and a lower limit is chosen. It is a gate
  for bandwidth, not for access. Whoever has that SSH access already has the account.
- **A machine reached through the relay** uses Control v2. There the daemon itself refuses
  `browser_tab.*`.
- **The phone** needs its own ADR, for watching and separately for input. Pages show more than a
  shared terminal does, and pairing trusts the hosted service at one point
  ([decision](2026-12-22-terminal-phone-watch.md)). Until then the daemon refuses `browser_tab.*` to
  every relay and peer connection. Frames leave the machine only over the owner's own SSH access.

### 7. Access and trust

- **Only the owner's local socket.** `browser_tab.*` needs a connection that authenticated with the
  local token, including one forwarded over the owner's SSH access. Agent tokens, browser tokens,
  Control v2 and peer connections get `forbidden`. An agent therefore cannot use its tools to act as
  the user. A program that can read the local token can, and that token already allows starting
  agents.
- **A browser token covers one conversation.** A provider's process may read it. In step 1 it allows
  registering pages and sending frames, so the worst it can do is draw a false page in its own
  conversation's tab, which takes no input yet. From step 2 it only forwards browser calls. Pages and
  frames then come from the host the daemon started, so nobody can type into a false page.
- **The pause limits the browser tools, not the account.** An agent that may run any command as this
  user could still read the browser's files or memory. The sandbox and permission mode of the
  conversation decide that, as they do today.
- **The origin policy applies to the user too.** An address typed in the tab passes the same check
  and the same proxy. A refused address links to Settings → Browser. The tab cannot widen the policy.
- **Input events and frames are not kept.** The user's keys, text and pastes go only to the browser
  host, and the tab's frames only to the desktop that watches. Neither is part of an agent's answer,
  and neither is journaled, logged, uploaded or put in a notification. The last picture stays in
  memory until its tab closes.
- **What is on the page is not hidden from the agent.** The promise above covers the channel, not the
  page. When the agent has access, it can read an ordinary field that the user filled in
  (`browser_inspect`), and a capture shows whatever the page shows. Only the values of password,
  one-time-code and card fields are redacted from text, as today. A field that was one of these stays
  redacted until its document closes, so a "Show password" button does not change that. A capture is
  not redacted.
- **Page text is untrusted.** Titles are plain text of at most 256 characters, without control
  characters or bidirectional overrides. The tab shows the origin apart from the title.
- **The browser is no weaker.** Its sandbox stays on, its profile stays temporary, and no debugging
  port is opened.

### 8. Limits

These are provisional until the measurements in section 9 exist.

| What | Limit |
| --- | --- |
| Frames for a watched page | 20 a second, and one not yet drawn by the client |
| Frame size | 512 KiB before base64, so it fits one 1 MiB daemon frame. A larger one is skipped while newer ones follow; the last one is sent with lower quality, then smaller, until it fits |
| Connections that watch one page | 2 |
| Kept sessions | 2 for each conversation, 6 for each daemon; the one unused longest closes first, but never a paused or a watched one |
| Kept with nobody watching or using it | 2 hours |
| Text in one input message | 64 KiB |

At 20 frames a second, a page that animates all the time costs about 3 MiB/s on the local socket,
from the measured frame size and with base64.

### 9. How it is checked

No test needs provider quota: they use fake providers and local pages.

- **Step 1.** Frames reach only the watching connection and never the journal or the log. A page that
  nobody watches starts no screencast. A slow client gets fewer, newer frames. Stop releases a held
  button. Control v2, peer and agent connections get `forbidden`.
- **Step 2.** Each row of the table in section 4 and each way a kept session ends. No browser process
  or temporary profile is left after the daemon stops or is killed. Another conversation cannot use
  the session. A paused session keeps its place when all places are taken, and "Waiting for you"
  stays when its session expires.
- **Step 3, the agent's side.** An agent batch and user input at the same time, and an observation
  that began before the user's act.
- **Step 3, the user's side.** A press from a client that paints late, after a navigation, a scroll,
  a dialog opened by a timer, and a label that changes in place from "Edit" to "Delete". The same
  with several frames in a row skipped for their size. In each case the page gets no press and the
  tab gets a new picture. Focus moved by the agent while the user types.
- **Step 3, the pause.** A pause on one page while a capture is pending on another, and the user
  continues before that capture ends: its answer is `USER_IN_CONTROL` and no file is left. The same
  for a wait, a request and a queued action.
- **Step 3, privacy.** Two separate tests. The first types a marker and looks for it in every message
  to the agent, the journal and the log, while the agent does not observe. The second lets the agent
  observe after the pause. It expects the marker from an ordinary field and in a capture, expects it
  redacted from a secret field also after "Show password", and expects that the tab said so before.
- **Step 3, input.** Vietnamese composition, a `<select>`, a date field and a dialog. A lost
  connection with a button held.
- **All steps.** macOS, Windows and Linux, with installed Chrome and with Chrome for Testing.

**Performance** is measured before a step merges, as p50 and p95, and the limits in section 8 are set
again from the results. Step 1: from a change in the page to the frame painted in Qt, and the CPU of
the daemon, the desktop and the browser with a page at rest, scrolling and animating. Step 3: from an
input event in Qt, through the daemon, to the frame that shows it painted in Qt. The numbers under
"Context" are only the browser's part of that path.

## Consequences

- The user can follow what an agent does in a page, correct it, and sign in for it.
- A browser started by the daemon lives in the daemon's service. Kept pages use memory after the
  turn, which is why the number is small.
- The daemon gains a relay for browser calls and a process to supervise. The turn-end file and the
  Codex clean-up call are no longer needed.
- After a sign-in, an agent can act as the user on that site. The pause protects the password, not
  the account.
- A user who keeps clicking makes the agent observe again each time.
- A press can be refused because the page changed. On a canvas that never rests, it can be refused
  every time.
- Text looks softer than in a real browser window on a high-density screen, because frames stay at
  the page's CSS size.
- Sites that need a passkey, or that refuse a headless browser, cannot be signed in to here.

## To settle while building

1. **Codex and the token (step 1).** Codex gets its browser server for the whole process, which
   several conversations can share, and `faifocode_agents` for each thread. Whether a thread's
   configuration can add the token to the process-wide server entry is not verified. If it cannot,
   the whole entry moves to the thread.
2. **Sharpness (step 1).** Whether one still picture at the screen's scale, taken after the page
   comes to rest, looks better without disturbing the page.
3. **Copy and paste, and file choosers (step 3).** Neither is proven in a headless browser yet.
4. **The element check (step 3).** The picture and the note of the element are not made at the same
   instant. A prototype must show, on a page that changes all the time, that a press lands on what
   was painted under it, except for a change between the check and the press. If it cannot, step 3
   ships with an exclusive "take control" instead.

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
  takes two extra clicks and the agent stands still. It is safer than the checks in section 5, which
  cannot rule out a change in the last moment. It remains for sign-ins, and is the way back if the
  element check does not hold.
- **Keep pages by keeping the provider's worker alive.** Claude ends its workers with each query, and
  each provider would need its own rule.
- **Take a screenshot every second.** Less code, but it costs the same at rest as in motion and is
  too slow for typing.
- **A video stream.** Less bandwidth in motion, which a local socket does not need, and an encoder and
  decoder to ship. It is an option for step 4.
