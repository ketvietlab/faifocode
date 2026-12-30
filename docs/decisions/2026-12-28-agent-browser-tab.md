# The agent's browser is a tab the user can watch and use

Status: accepted for step 1; steps 2 to 4 and the optional Chrome window proposed
Date: 2026-12-28

Changes [ADR 0011](0011-browser-tools-for-all-providers.md) in two points. From step 1, the browser
worker talks to the daemon over a new local protocol, which that record excluded. From step 2, the
daemon and not the provider owns the browser. Its origin policy, settings and approval rules stay.
Step 3 also adds a signal to [ADR 0112](0112-waiting-for-you-state.md). The limits below are design
choices, not measurements, unless a line says "measured".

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

The tab shows the screencast of the same page the agent works on. The browser runs headless by
default and the desktop does not embed a browser engine. A local desktop with a display can opt
into a Chrome window for that same page (section 10).

This keeps one browser for every case: the desktop closed, a Linux host without a screen, and later
the phone. Embedding is compared under "Alternatives considered".

### 2. Four steps, each useful alone

| Step | The user gets | Needs |
| --- | --- | --- |
| 1. Watch | A tab for each page with its live picture, and the agent's own pointer | A channel from the worker to the daemon and from there to the desktop |
| 2. Keep | Pages that stay after the turn | The daemon starts the browser and closes it |
| 3. Act | Clicking, typing and signing in | Step 2; one input order for the user and the agent |
| 4. Elsewhere | A Linux machine's window, then the phone | Bandwidth measurements; the phone needs its own ADR |

Step 3 depends on step 2 for two reasons. A sign-in is worthless on a page that ends with the turn.
And what the user types must go only to a process the daemon started, never to one that a provider
started.

**Each step is accepted on its own.** Step 1 takes no input, so it can be accepted and built while the
later ones are still discussed. The status line then names the steps, for example "accepted for step
1; steps 2 to 4 proposed".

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

**The tabs.**

- Each page is one tab, and the user opens and closes it like any other. The tab holds only the
  picture: no header, no page list and no button. It is named by the page's title. Its tooltip has
  the whole title and, on a line of its own, the address.
- The pane has the pages of the selected conversation. Another conversation brings its own.
- Each click on "Show Browser" in the transcript opens or raises one tab for the page the agent
  used last, or an open page if there is no active page. The action is offered again when that page
  is not in front or the pane is hidden. Pages opened by the agent or site never add tabs on their
  own, even if the conversation already has browser tabs or the agent starts another turn. A page
  update leaves the keyboard focus, current tab and hidden pane alone. Tabs belong to a conversation,
  keep their order when the user returns to it, and are not kept over an app restart.
  Changed on 2026-12-30 after users still saw unexpected tabs. The earlier rule let one click open
  every page and let later pages add tabs as long as one remained. The approved specification in
  `specs/002-agent-browser-tab-watch/` records the original rules for step 1.
- The picture is scaled to fit. The tab never resizes the page, because the agent's viewport is part
  of its visual comparisons.
- The agent has its own pointer, drawn over the picture, and it never looks like the user's. It is a
  dart in Faifo Design's accent colour with the provider's name and the action ("Claude · Click"),
  never the typed text, and a ring where it presses. The agent does not wait for its movement.
- When a page is over, the tab in front keeps the last picture, dimmed, and says why. The tabs of
  other pages that are over go. The next page takes the place of the tab that stayed.
- They use Két kit widgets and tokens, and are mocked in light and dark before they are built.

The later steps still name controls in the tab: Keep, Pause, an address to type and a turn stopped
from the tab. Where these go is decided with their step.

**Stop** is the one in the conversation. The daemon also tells the worker: operations in progress
end with `TURN_STOPPED` and no new press starts, but a button or key that is down is still released.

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

`browser_hand_over` takes the session, a reason and one line for the user. In step 2 the reason is
`result` or `other`: the page is kept for the user to look at. Step 3 adds `sign_in` and `captcha`,
because only then can the user do something there (section 5).

**What ends a kept session:** the user closes it; the conversation is archived or deleted; nobody
watched or used it for 2 hours; the browser settings change; the daemon stops; or a limit in section
8 needs its place. The tab then offers to open the address again, without the sign-in.

- A session that is watched or, from step 3, paused never loses its place to another one. When such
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
  terminal does. The message says which conversation it belongs to and how to end it.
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

**While paused,** every call of the agent on that session fails at once with `USER_IN_CONTROL`, except
one kind of close call (below). What the page logs or requests during that time is dropped, and older
snapshots are stale.

**What the agent does meanwhile.** It does not try again and does not wait in a call:

- `USER_IN_CONTROL` gives the reason (`sign_in`, `captcha` or `user_paused`) and says: do not call
  this session again, a message will come when the user has finished. Go on with work that does not
  need the session, or end the turn and say what is left. The host instructions and the browser skill
  say the same.
- **A conversation with a paused session and no running turn always says "Waiting for you",** whoever
  started the pause and however the turn ended, also by Stop or a failure. This is a third signal for
  ADR 0112, beside `request_user_decision` and the question in the last answer.

**"Let the agent continue"** is the only way to give the agent its access back, and only the user can
press it.

- After a sign-in, the tab first says what it allows: the agent can read what is still on the page
  and act on that site as the signed-in user, until the session closes. That includes
  `browser_session_request`, which sends the session's cookies. If a secret field still has a value,
  the tab asks for confirmation.
- **The turn has ended:** the button reads "Continue with the agent". One daemon operation ends the
  pause and sends the user's message "I am done in the browser. Continue.", which is shown in the
  conversation. That starts a turn and clears "Waiting for you" by the usual rule. If the turn cannot
  start, the session stays paused.
- **A turn is still running:** the agent gets its access back. If the pause refused one of its calls,
  the daemon sends the same message into the running turn, as one the user types during a turn. Not
  every provider can take that. For the others the daemon starts a turn with it when this one ends.
  If no call was refused, the agent noticed nothing and no message is sent.
- A user who writes their own message instead starts a turn, but the session stays paused and the
  agent is told so.

**Asking for a sign-in.** `browser_hand_over` with `sign_in` or `captcha` pauses the session. That
helps only if the user has a place to act:

- A desktop that shows the tab with input says so in its `daemon.hello`, because the token does not
  show it. A machine's window does not say so before step 4. This is not an access check.
- The daemon remembers, also after a restart, that such a client has connected. It need not be
  connected at that moment, because the user may open the desktop later.
- If the daemon has never seen one, or has no step 3, the call fails with `HAND_OVER_UNAVAILABLE` and
  the session is neither paused nor kept. The error tells the agent to say in its answer which site
  needs a sign-in, and to go on without it.
- The agent's line becomes the open question of the conversation (`question_summary`), and the daemon
  adds where to act: "Open this conversation in FaifoCode on build-host." A phone or a machine's
  window can show it without the tab. The tool also asks the agent to end its answer with that
  sentence, for clients that do not show the field.

**Ending a pause without the tab.** Nothing here needs a picture of the page:

- "Close Browser" on the transcript's browser row, in every window on the owner's local socket. That
  includes a machine's window over SSH.
- "Mark as done" also closes the paused sessions of that conversation, because nothing waits for them
  any more. It asks first if the user has acted in one.
- A phone or a window over the relay can do neither, but it can answer with a message. The agent may
  then close a session that it handed over and that the user has not touched. This is the one call
  that a pause allows, and it shows the agent nothing.
- Otherwise the session ends after the 2 hours in section 8.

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
  one-time-code and card fields are redacted, and only from text.
- **Redaction that stays is new in step 3.** Today a field counts as secret only while the page marks
  it so. After "Show password" has turned it into a text field, its value can be returned. From step 3
  such a field stays redacted until its document closes. `inspection.mjs` and `observation.mjs` keep
  separate lists today, so both change.
- **Page text is untrusted.** Titles are plain text of at most 256 characters, without control
  characters or bidirectional overrides. The address is apart from the title, in the tab's tooltip.
  From step 3, when the user types into the page, it stays in sight.
- **The browser is no weaker.** Its sandbox stays on, its profile stays temporary, and no debugging
  port is opened.

### 8. Limits

The first two rows and the number of connections are built in step 1. The frame limits are
confirmed by the step 1 measurements below. The other rows belong to later steps and stay
provisional.

| What | Limit |
| --- | --- |
| Frames for a watched page | 20 a second, and one not yet drawn by the client |
| Frame size | 512 KiB before base64, so it fits one 1 MiB daemon frame. A larger one is skipped while newer ones follow; the last one is sent with lower quality, then smaller, until it fits |
| Connections that watch one page | 2 |
| Kept sessions | 2 for each conversation, 6 for each daemon; the one unused longest closes first, but never a paused or a watched one |
| Kept with nobody watching or using it | 2 hours |
| Text in one input message | 64 KiB |

#### Step 1 measurements

Debug builds, 30 seconds for each scenario, CPU in percent of one core. The local page was a
screen of text under a row of bars that encode the time, scrolled or with moving boxes. "No tab" is
a running turn with no page open. "Changes" changes the page twice a second; all 60 changes of a run
with the wider buffer were shown. "Before" is without the wider send buffer described in the
[daemon architecture](../daemon-architecture.md#the-agents-browser-tab).

| System | Scenario | Frames/s | p50 ms | p95 ms | Daemon | Desktop | Worker | Browser |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| macOS 27, arm64, 12 CPUs, real window | no tab | - | - | - | 0 | 15 | 0 | 1 |
| | rest | 0 | - | - | 0 | 16 | 0 | 1 |
| | changes | 4.0 | 50 | 64 | 2 | 19 | 6 | 15 |
| | scrolling | 19.3 | 42 | 62 | 4 | 16 | 12 | 33 |
| | animating | 19.3 | 56 | 79 | 3 | 15 | 11 | 34 |
| The same, before | changes | 1.3 | 991 | 1200 | 1 | 15 | 3 | 10 |
| | scrolling | 1.4 | 771 | 822 | 1 | 9 | 13 | 42 |
| | animating | 1.5 | 684 | 734 | 1 | 8 | 12 | 43 |
| Linux, x86_64, 28 CPUs, container with a virtual X server | no tab | - | - | - | 0 | 385 | 2 | 0 |
| | rest | 0 | - | - | 0 | 274 | 0 | 0 |
| | changes | 4.0 | 125 | 140 | 3 | 253 | 14 | 41 |
| | scrolling | 18.5 | 134 | 166 | 13 | 161 | 55 | 235 |
| | animating | 18.7 | 139 | 170 | 12 | 163 | 44 | 230 |
| Windows 10, x86_64, 16 CPUs, no display (Qt offscreen) | no tab | - | - | - | 0 | 14 | 1 | 0 |
| | rest | 0 | - | - | 0 | 14 | 0 | 0 |
| | changes | 4.0 | 98 | 106 | 9 | 38 | 7 | 18 |
| | scrolling | 12.8 | 132 | 173 | 28 | 77 | 33 | 141 |
| | animating | 14.6 | 118 | 149 | 25 | 74 | 22 | 115 |

macOS ran Chrome for Testing and Linux installed Chrome; Windows ran Chrome for Testing. The load
average was 1.4 to 4.2 on macOS and 3.7 to 7.6 on Linux, and was not recorded on Windows.

- **20 frames a second** is kept. macOS reaches it and is bounded by it; Linux is close. Without a
  display, Windows reaches 13 to 15; a real window there was not measured.
- **One picture not yet drawn** is kept: pictures do not pile up behind a slow client.
- **512 KiB** is kept: the largest picture measured was 382 KiB.
- A page that animates all the time costs about 8 MiB/s on the local socket at 19 frames a second
  and pictures of about 320 KiB, with base64.
- The desktop's CPU with a tab at rest is what it is with no tab. It was high under the virtual X
  server, with or without a tab, which draws in software.
- No result makes the tab unusable.

### 9. How it is checked

No test needs provider quota: they use fake providers and local pages.

- **Step 1.** Frames reach only the watching connection and never the journal or the log. A page that
  nobody watches starts no screencast. A slow client gets fewer, newer frames. Stop releases a held
  button. Control v2, peer and agent connections get `forbidden`.
- **Step 2.** Each row of the table in section 4 and each way a kept session ends. No browser process
  or temporary profile is left after the daemon stops or is killed. Another conversation cannot use
  the session. `browser_hand_over` refuses `sign_in` and `captcha`, and nothing is paused.
- **Step 3, the agent's side.** An agent batch and user input at the same time, and an observation
  that began before the user's act.
- **Step 3, the user's side.** A press from a client that paints late, after a navigation, a scroll,
  a dialog opened by a timer, and a label that changes in place from "Edit" to "Delete". The same
  with several frames in a row skipped for their size. In each case the page gets no press and the
  tab gets a new picture. Focus moved by the agent while the user types.
- **Step 3, the pause.** A pause on one page while a capture is pending on another, and the user
  continues before that capture ends: its answer is `USER_IN_CONTROL` and no file is left. The same
  for a wait, a request and a queued action. A paused session keeps its place when all places are
  taken, and "Waiting for you" stays when it expires.
- **Step 3, a running agent.** With a fake provider: the text of the refused call; "Waiting for you"
  after the turn ends normally, by Stop and by a failure; one message, and only one, when the user
  continues during the turn, also with a provider that takes none during a turn; no message when no
  call was refused.
- **Step 3, nowhere to act.** A daemon that only a machine's window has used refuses the hand-over.
  After a desktop with input has connected once, it accepts one, also after a restart. Then a
  machine's window shows the question and can close the session, and a client like the phone gets the
  question's text, can answer it, and the agent can close the untouched session but not one that the
  user has acted in.
- **Step 3, privacy.** Two separate tests. The first types a marker and looks for it in every message
  to the agent, the journal and the log, while the agent does not observe. The second lets the agent
  observe after the pause. It expects the marker from an ordinary field and in a capture, expects it
  redacted from a secret field also after "Show password", and expects that the tab said so before.
- **Step 3, input.** Vietnamese composition, a `<select>`, a date field and a dialog. A lost
  connection with a button held.
- **All steps.** macOS, Windows and Linux, with installed Chrome and with Chrome for Testing.

Step 1 ran the whole path on Windows with both browsers, on macOS with Chrome for Testing and on
Linux with installed Chrome. Not run: installed Chrome on macOS, where the test machine has none,
and Chrome for Testing on Linux, whose sandbox cannot start on a host that restricts unprivileged
user namespaces, so the worker reports no browser. Windows ran without a display.

**Performance** is measured once a step's parts have merged into `integration` and before the step
is promoted from there, as p50 and p95, and the limits in section 8 are set again from the results.
Step 1: from a change in the page to the frame painted in Qt, and the CPU of the daemon, the desktop
and the browser with a page at rest, scrolling and animating. Step 3: from an input event in Qt,
through the daemon, to the frame that shows it painted in Qt. The numbers under "Context" are only
the browser's part of that path.

### 10. Optional local Chrome window

**Settings → Browser.** **Open a Chrome window for agent sessions** is off by default. It applies
to browsers launched after the change. A running headless browser cannot acquire a window, and a
running window stays in its launch mode until it closes. The worker launches Chrome in its own
temporary profile with no pre-existing sign-ins by default. An agent session can explicitly ask
for a [saved agent login](2026-12-30-browser-saved-logins.md). The window needs no extension. On a
host without a desktop session, the worker runs headless and reports why it could not show a
window. Settings shows the worker's reason: no display, no engine that supports a window, or a
failed window launch. The choice is stored in the shared browser-tools settings as
`openChromeWindow` and reaches provider MCP launches as `FAIFOCODE_BROWSER_WINDOW`. Older files
use the off default.

**Opening and showing.** The worker launches Chrome without activating it and adds
`background: true` to its `Target.createTarget` calls for pages inside a browser context.
The local owner can click **Show Chrome** to send the conversation and page IDs to the daemon.
The daemon checks that the named page still has a window and asks that conversation's current
worker to raise it with `bringToFront`. A popup opened by the page itself can still bring Chrome
to the foreground. Older workers and daemons omit the window state, so the desktop offers the
existing in-app preview on those connections.

**One page in two places.** **Show Browser** opens the in-app tab on request, as in section 3.
**Show Chrome** sits next to it on the transcript's browser row when the agent has a live local
window to show. Showing Chrome leaves the in-app tab selection alone. Both actions use the
secondary button style. At 100% UI zoom each button is 22 px high with 12 px text and 8 px padding
on each side. These dimensions scale with UI zoom, and the buttons can wrap in a narrow transcript.
The tab still contains only the page preview. Both views show the same page, at the agent's
viewport, with a single agent pointer in each view. With a Chrome window, the pointer in its
screencast comes from the page overlay, so Qt does not paint another one over it.

**Pointer.** The worker draws the same accent dart, provider and action label, and press ring in
an isolated world with a closed shadow root. The overlay does not receive pointer events or expose
typed text. Page code can see the host element but cannot read the isolated world's objects or the
closed shadow contents. The worker excludes the overlay and its host from agent observations and
excludes the pointer from agent screenshots. The live preview is a separate output for the owner.

**Input and lifetime.** The user can click and type in the native window. Step 3's input ordering,
stale-view checks and pause do not yet apply to native input. A user can change a page between an
agent's observation and its next action, or move focus while the agent is typing. Closing the window
closes its pages for the agent and ends their live previews. With the current turn lifetime, open
pages and the temporary profile are discarded when the turn ends. Only a login explicitly saved
under the saved-login ADR may outlive the turn. The same origin checks and proxy apply to navigation
from the window, and the worker still refuses downloads and handles dialogs as before. Section 7's
sandbox, profile and connection restrictions apply in both modes.

**Worker verification.** On macOS, Chrome for Testing 153 preserved the foreground process
through launch, opening a page, navigation, filling a field and taking a screenshot.
A page-created popup could activate Chrome. An occluded window could still process input and
paint its preview. While minimized, direct CDP capture timed out after 2.5 seconds, and one-shot
screencasts with and without a watcher at scales 1, 1.25 and 2 did not return a new frame after
input. The worker now returns `WINDOW_MINIMIZED` in under one second in that case. The window
stays minimized, input can still work, and capture resumes after the user restores it.
Windowed Chrome and the live pointer passed worker checks on a Windows desktop and on Linux
with Xvfb. Headless fallback passed in Windows Session 0 and on Linux without a display.
Alternate macOS Spaces and the CPU cost of windowed mode remain unmeasured.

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

1. **Codex and the token (step 1): settled.** Codex gets its browser server for the whole process,
   which several conversations can share. A thread's configuration can add the token to that entry
   with one dotted key for each variable, `mcp_servers.faifocode_browser.env.NAME`. The process's own
   variables stay, and each thread starts its own server. An `env` object would replace them, the
   origin policy included, so it must not be used. Checked with codex-cli 0.180.0; a test keeps it so.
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
- **Always show the browser's own window.** A window alone loses the user's in-app tab and cannot
  serve a host without a display. Section 10 keeps the tab and headless default, lets the owner
  opt into a window, opens targets in the background, and falls back to headless without a display.
- **Drive the user's everyday Chrome through an extension.** This would need an extension install
  and grant the agent access to the user's existing profile and signed-in sites. A separate temporary
  profile gives each agent session a clean start and can be discarded with the turn.
- **Float a FaifoCode window around the live preview.** It would move the same streamed picture
  into another desktop surface, with the same image quality and native UI missing from the frames.
  A Chrome window gives the user the native page and controls directly.
- **An exclusive "take control" and "hand back".** Simple to explain, but every small correction
  takes two extra clicks and the agent stands still. It is safer than the checks in section 5, which
  cannot rule out a change in the last moment. It remains for sign-ins, and is the way back if the
  element check does not hold.
- **Let a refused call wait until the user has finished.** The agent would go on by itself. But a
  sign-in can take many minutes, the turn can do nothing else meanwhile, and each provider decides
  how long a tool call may run.
- **Keep pages by keeping the provider's worker alive.** Claude ends its workers with each query, and
  each provider would need its own rule.
- **Take a screenshot every second.** Less code, but it costs the same at rest as in motion and is
  too slow for typing.
- **A video stream.** Less bandwidth in motion, which a local socket does not need, and an encoder and
  decoder to ship. It is an option for step 4.
