# Watch a terminal session from the phone

Status: accepted (product owner, 2026-12-22); not implemented
Date: 2026-12-22

Design for [#617](https://github.com/ketvietlab/faifocode/issues/617), part of the terminal epic
[#599](https://github.com/ketvietlab/faifocode/issues/599). The owner accepted all four points put
to them: the app keeps the PTY and mirrors it, the phone is read-only, only FaifoCode Pro terminals
can be shared, and the limits in section 6. Those limits are design choices, not measurements.

## Context

A build or a deployment runs in a terminal tab, and the user wants to follow it from the phone.

What the code does today:

- **The app owns the shell.** `TerminalTab` owns a `TerminalSession`
  (`core/src/terminal/TerminalTab.h`), which owns the `PtyProcess` and the libvterm parser
  (`core/src/terminal/TerminalSession.h`). The daemon has no operations for these
  terminals; its `pty.*` operations run shells on a Linux host only
  ([decision](2026-12-22-linux-machine-terminal.md)). Before the decision below,
  `docs/daemon-architecture.md` listed PTYs under what the *target* daemon owns, while terminal
  ownership remained in the app.
- **Parsing is separate from drawing.** `TerminalSession::feedOutput` takes bytes from any source,
  and `contentChanged` tells the view that the parsed screen changed. A program's synchronized
  update raises it once, at its end.
- **History is bounded.** A session keeps 5,000 lines (`maximumScrollbackLines` in
  `core/src/terminal/TerminalSession.cpp`).
- **A paired phone already has a live path.** `RemotePeers`
  (`apps/daemon/src/transport/RemotePeers.cpp`) serves peer connections to devices pinned on this
  Mac, with messages of at most 64 KiB. Its 50 ms timer runs only while a peer is connected.
- **FaifoTerm and Lite have no daemon link.** They are built from `core/`, which must build
  without any Pro directory.

## Decision

### 1. The app keeps the PTY and mirrors the screen while someone watches

| | PTY owned by the daemon | Stream mirrored from the app (chosen) |
| --- | --- | --- |
| Watch after the app quits or crashes | Yes | No |
| Watch a machine with no desktop app | Yes | No |
| Cost of a session nobody watches | Every byte of output and every key crosses one more process, always | None beyond today (section 7) |
| Typing latency on the Mac | Adds a socket round trip for each echoed key | Unchanged |
| Attack surface | The process that remote clients reach can also start and write to shells | No path from a remote client to a shell's input |
| Daemon update | The daemon may be asked to exit when idle, so shells would have to block or survive that | Shells do not depend on the daemon |
| FaifoTerm and Lite | Keep an app-owned PTY, so two ownership models remain | One ownership model |
| Size of the change | Move process lifetime, environment, resize and input on macOS, Linux and Windows | An encoder in Pro, a forwarder in the daemon, a viewer on the phone |

**Decision: mirror from the app.** It meets the CPU rule by construction and never gives a
remote client a way to a shell.

**Its price:** watching works only while FaifoCode Pro runs and the Mac is awake. If the app quits
or crashes, its shells end too, as today, and the phone shows that the session ended. Watching does
not keep the Mac awake. Encoding runs on the app's UI thread while a phone watches.

The choice can be revisited. The terminal of a Linux machine has its PTY in the host's daemon, by
[its own decision](2026-12-22-linux-machine-terminal.md), and is not shared with a phone. What the
phone receives does not say who owns the PTY, so a daemon-owned session could later send the same
frames.

### 2. The phone receives screen content, not terminal bytes

The app sends the parsed screen: lines of text with colours and attributes, the cursor and the
grid size. It does not forward the PTY's bytes, because:

- a byte stream cannot start in the middle: a cut escape sequence, the alternate screen or a
  changed palette would leave the phone with a wrong picture;
- bytes must all be delivered, so `yes` or a verbose build would set the bandwidth; screen states
  can be skipped, because the latest one is enough;
- the phone would need its own terminal emulator, fed with untrusted escape sequences.

Every line has a number that only grows as output scrolls. A frame holds the number of the
screen's first line and only the lines the phone does not have yet, so scrolling does not send a
line twice. The alternate screen (vim, top) has its own rows and no history, and leaves the line
numbers as they are. A resize or Restart Session starts a new **epoch**: earlier line numbers no
longer apply, and the next frame is a full screen.

The phone shows the Mac's grid as it is, with zoom and pan. It cannot resize the terminal.

### 3. Read-only

The phone can list shared terminals, start and stop watching, and ask for older lines. There is no
message for input, paste, signals, resize or restart. The daemon refuses any other terminal
operation, and the app's encoder holds a `const TerminalSession&`, so it cannot call `sendBytes`.

Input is not a later switch on this design; it needs its own ADR. Input to a shell is full control
of the account, and pairing trusts the hosted service at one point ("Trust boundaries" in
`docs/daemon-architecture.md`). That ADR would have to settle at least a separate capability, a
separate choice for each tab and a confirmation on the Mac.

### 4. Sharing is off, and turned on for one tab

- **Which sessions.** Terminal tabs of FaifoCode Pro on this Mac: the terminal panel and the
  terminals opened as tabs of the Agent Workspace. FaifoTerm and Lite show no sharing command.
- **Turning it on.** "Share with Paired Devices" in the tab's and the terminal's context menu. The
  first use explains that paired devices see this screen and its new output, including any secret
  it prints. Signed out, or with no paired device, the item is disabled and says why.
- **Who can watch.** Any device pinned on this Mac whose connection grant has the
  `terminal.watch` capability. The grant is necessary but never sufficient: the tab must be shared
  on this Mac. Agents get no operation to share or read a terminal.
- **What is covered.** The screen when sharing starts, and output after it. Lines that had already
  scrolled off are never sent.
- **When it ends.** Stop Sharing, closing the tab or its window, or quitting the app. Restart
  Session keeps it, because the tab still shows it. After a daemon restart the app registers its
  shared tabs again. Sharing is not saved: a new tab, a new launch and a tab restored by Resume
  (#613) start unshared.
- **When the shell exits.** The phone keeps the last screen and shows the exit code.

### 5. The tab says so

| State | On the tab |
| --- | --- |
| Not shared | Nothing |
| Shared, nobody watching | A phone icon; tooltip "Shared with paired devices" |
| Being watched | A different, filled icon; tooltip "Watched by" and the device names |

The states differ by icon shape and accessible name, not by colour alone. While a shared
terminal's tab is out of sight (hidden panel, another workspace page), the window's status bar shows
the number of shared terminals, with commands to go to one and to stop sharing all. The states are
mocked in light and dark before any of this is built.

### 6. Bounds

| What | Limit |
| --- | --- |
| Frames | At most 5 a second for each watch, and one unacknowledged by the phone |
| Frame size | 40 KiB encoded, so it always fits one 64 KiB message |
| Bandwidth | 32 KiB/s on average for each watch, with bursts up to 128 KiB |
| Grid | 500 columns by 200 rows; the rest is cut and marked as cut |
| Lines scrolled off between two frames | The newest 200; older ones are counted as skipped |
| Older lines on request | Pages of 200 lines or 40 KiB, one request at a time |
| Shared terminals | 8 for each Mac |
| Watches | One for each device, two devices for each terminal |

The bandwidth limit is about 113 MiB an hour in the worst case. An idle screen sends nothing; the
cursor's blink is drawn by the phone.

When a frame is full, the current screen goes first, then the newest scrolled lines. Lines that did
not fit stay pending, and the frame says that it is not complete. Because of the acknowledgement, a
slow phone gets fewer, newer frames and no queue grows for it.

**Nothing is stored.** The daemon forwards a frame to its one device and forgets it. Frames, titles
and directories are never written to the journal, a log, an upload or a notification. Command
results, which the journal may keep, carry only ids and codes. The phone keeps lines in memory only.

**Peer connection only.** Terminal frames need the direct encrypted peer connection, whose session
descriptions are signed by the two pinned devices. They use neither the message-socket fallback nor
the command mailbox. Without a peer connection the phone says that watching is unavailable.

**Reconnect.** A lost connection ends the watch, and the daemon keeps no replay buffer. The phone
starts a new watch and names the epoch and the last line it has:

- same epoch: the current screen, plus the newest 200 lines it missed. Older missed lines are
  shown as a gap, which it can fill with requests while the session still has them;
- another epoch: a full screen, and the old lines are dropped.

Frames carry their watch's id, so a late frame of an earlier watch is ignored.

### 7. A session nobody watches costs no extra CPU

The work exists only while a watch exists:

| State | In the app | In the daemon |
| --- | --- | --- |
| Not shared | No object, connection, timer or message | Nothing |
| Shared, nobody watching | One registration when sharing starts, one message when it stops | One entry: an id and its connection |
| Watched, no output | An encoder waiting for a signal | A lease timer |
| Watched, output | At most 5 encodings a second for each watch | Forwards each frame |

What guarantees it:

1. **The encoder is created by a watch and destroyed with it.** Only then is it connected to
   `contentChanged`. `outputReceived` and `feedOutput` are not touched, so PTY bytes are not copied
   for sharing in any state.
2. **Events, not polling.** The first change after a frame starts one single-shot timer. Sharing
   adds no repeating timer in any state.
3. **The list is asked for, never pushed.** A shared, unwatched tab sends nothing when its title or
   output changes. The daemon asks the app for titles when a phone opens the list.
4. **A forgotten watch ends.** The daemon ends it when the phone stops it, leaves the foreground,
   loses its connection, is revoked, or has not renewed it for 60 seconds. The app destroys every
   encoder when its daemon connection closes.

One addition is always present: the session counts the lines trimmed from its history, one integer
addition for each line past 5,000. Line numbers need it.

**How it is checked.** A test asserts that `contentChanged` has no extra receiver, and that no
encoder exists, before a watch and after it ends in each of the ways above. The benchmark of #600
runs with a tab not shared, shared and watched. The first two must match the recorded baseline
within its noise. The third is posted on the implementation issue, and the epic's CPU gate applies
to it: at 15% or more, or with sustained CPU while idle, work stops and the owner is asked.

### 8. Terminal output and phone messages are untrusted

**Output, on its way to the phone**

- Only the existing parser in the app reads escape sequences. A frame has text, a fixed set of
  attributes and colours. Clipboard requests, link targets, images and any other sequence have no
  field in it.
- The encoder drops control characters. Titles are plain text of at most 256 characters, without
  control characters or bidirectional overrides.
- The phone draws text. It opens nothing, makes no links and copies only what the user selects. It
  checks sizes, line numbers and column totals, and ends the watch on a frame that breaks them.
- Watched text never enters an agent's context.

**Messages from the phone**

- Listing, watching and asking for older lines are sealed commands, checked against the pin, the
  grant and the capability like other commands. Acknowledgements and renewals are small control
  frames.
- Ids are random and bounded, and numbers are range-checked. The app checks again that the tab is
  still shared and that a requested line is not older than the share.
- The daemon forwards frames only for a terminal registered by the same local connection, and only
  to the device that watches it.
- The start of a watch is recorded in the remote audit with the device and the time, without
  title, directory or text.

**What this does not protect.** A user who shares a tab and then prints a secret shows it to every
device that watches. The hosted service cannot read frames, but it can see when they are sent and
how large they are.

### 9. Ownership and compatibility

- `core/src/terminal` gains only general interfaces: reading a tab's session, line numbers, a
  place for a status icon on the tab, and a hook for extra menu items. It knows nothing of sharing.
- Pro owns the encoder, the menu commands and the registration, over its existing daemon
  connection.
- The daemon owns authorization, leases, limits and forwarding.
- The feature is named `terminal.watch/1`. The daemon offers it on a peer connection only when the
  grant allows it. If any side lacks it, the phone shows no terminals and the Mac shows no sharing
  command. This must be negotiated first, because `RemotePeers` closes a connection that sends an
  unknown frame.
- Terminal frames share the events channel with conversations. They need their own rule in
  `RemotePeers`: a frame that does not fit the queue is dropped, whereas today that closes the
  connection. Transcript pages are read only while the queue is empty, so the single
  unacknowledged frame also keeps terminals from starving conversations.

## Consequences

- A long build can be followed from the phone, without a way to act on it.
- Watching stops when the app quits or the Mac sleeps.
- FaifoTerm, the main place of the epic's other features, cannot be watched. That would need a
  daemon link in an app that has none by design.
- Fast output is sampled: the phone may skip lines and has to ask for them.
- `docs/daemon-architecture.md` no longer lists PTYs under what the target daemon owns: desktop
  terminals stay with the app, and only a Linux machine's terminals run in its daemon.
  `docs/remote-clients.md` gains the protocol when it is built.
- Code starts only after the baseline of #600 is recorded.

## Alternatives considered

- **A daemon-owned PTY.** Compared in section 1. It is the right owner for a terminal on another
  machine, but every local terminal would pay for it.
- **The daemon opens the PTY and passes its descriptor to the app.** Shells could survive the app
  without the extra hop. Nobody would read the output while the app is away, so the program would
  block once the PTY's buffer fills. Windows would need a different mechanism.
- **Mirroring raw bytes, with a replay buffer.** The least work in the app. It needs an emulator on
  the phone, unbounded bandwidth or a corrupt picture, and a buffer filled even when nobody
  watches.
- **Sending images of the view.** No line format, but more bandwidth and CPU, no selectable text,
  and nothing to draw while the panel is hidden.
- **Sharing every terminal by default.** Nothing to turn on, but every secret printed in any tab
  would be readable from every paired device.
