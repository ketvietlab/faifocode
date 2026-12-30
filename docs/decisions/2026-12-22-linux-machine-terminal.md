# A Linux machine's terminal runs in its daemon

Status: accepted
Date: 2026-12-22

Settles "Terminal (later)" of [ADR 0144](0144-machine-windows.md) for the SSH route. It covers the
daemon and its protocol. The machine window's terminal is a separate change; section 9 lists what
it needs from `core/src/terminal`. The limits below are design choices, not measurements.

A machine window here is now the machine's workbench in the one window
([decision](2026-12-30-one-window-for-every-machine.md)).

## Context

A machine window has Chat, Git and Editor on the Linux host. Its terminal is disabled, because the
app's terminal starts a shell on This Mac.

What the code does today:

- **The app's terminal is local.** `PtyBackend` starts a shell with `forkpty` or ConPTY, and
  `TerminalSession` parses its bytes with libvterm.
- **The route is one connection.** The window speaks the daemon's local protocol over one forwarded
  socket (`docs/ssh-transport.md`): JSON frames of at most 1 MiB. The daemon drops a client with
  more than 2 MiB queued, and stops reading its requests above about 1 MiB.
- **The route breaks and comes back.** The tunnel reconnects by itself. A shell tied to the
  connection would die with every network change.
- **The daemon may exit when idle.** `daemon.prepare_upgrade` and `daemon.stop_if_idle` look only
  at active turns and background jobs.

## Decision

### 1. The host's daemon owns the PTY

FaifoEngine on the Linux host opens the PTY, starts the shell and keeps both while no client is
connected. The operations are named `pty.*` and advertised as the hello feature `pty/1`, by Linux
daemons only. A window on a daemon without it keeps the terminal disabled with "Update FaifoEngine
on this machine."

The first daemons with `pty/1` ended a session for any client, also while another one was attached.
Daemons that check it (section 3) advertise `pty.close_checked/1` as well, and the window needs
both: without the check, a tab closed during an outage could end a shell that another window has
taken since.

Terminals on This Mac do not change: the app owns them, with no daemon in between.

**This is not `terminal.watch/1`.** The phone design
([#1064](https://github.com/ketvietlab/faifocode/pull/1064)) is a separate protocol:

| | `terminal.watch/1` | `pty/1` |
| --- | --- | --- |
| Client | A paired phone | The owner's desktop, over SSH |
| Terminal | A shared terminal tab of FaifoCode Pro on the Mac | A shell on the Linux host |
| PTY owner | The app | The daemon |
| Content | Parsed screen, one way; frames may be skipped | Bytes, both ways; every byte in order |
| Input | None | Yes |
| Daemon buffer | None | Bounded, in memory, for reconnecting |
| Route | Peer connection, by grant | Local socket only |

Neither one turns the other on. A tab of a Linux machine has no command to share it with a phone;
showing a host's terminal there would need its own decision.

### 2. Only the owner's local socket

- `pty.*` is accepted only from a connection to the local socket that authenticated with the local
  token, including one forwarded over the user's SSH access. Control v2, peer connections and agent
  connections get `forbidden`.
- The SSH user already has a shell on that account. The daemon gives the same access, no more.
- `pty.open` names a folder that must resolve inside a registered worktree, with the same check as
  `fs.*`. **This is where the shell starts, not a sandbox**: the shell can go anywhere the account
  can.
- Input, output and environment are never logged, journaled or written to disk. The log has the
  session id, and when it opened and ended.

### 3. Operations

| Request | Does |
| --- | --- |
| `pty.open` | Starts a shell in `path` with `rows` and `columns`, and attaches the caller |
| `pty.attach` | Attaches to a session, from `offset` or from the start of the buffer |
| `pty.detach` | Leaves it running |
| `pty.write` | Sends input, as base64, with its `offset` in the input |
| `pty.ack` | Says up to which output offset the client has consumed |
| `pty.resize` | Sets the grid |
| `pty.close` | Ends the session and its processes |
| `pty.list` | Lists sessions: id, path, shell, start time, attached or not, foreground program, exit code |

The daemon sends `pty.output`, `pty.exited` and `pty.detached` only to the attached connection.
They are never broadcast.

**One client is attached at a time.** Attaching returns an attachment id, and `write`, `ack`,
`resize` and `detach` must carry it, so a stale connection cannot type or resize.

- A client that returns after a lost connection names its previous attachment and replaces it, even
  if the daemon has not noticed the loss yet.
- If the answer to an attach is lost with the connection, the client does not know that attachment.
  So it also sends a `client_id` of its own and counts its attempts. The daemon knows it again by
  the id and a higher attempt; an attempt held up on a dead connection cannot replace a later one.
- `pty.close` names the client's attachment too. It is refused while another client is attached, so
  a tab closed without a connection cannot end a shell that another window has taken since.
- Any other client gets `attached_elsewhere`, unless the user chose to take over. The previous
  client is then told with `pty.detached` and the reason `taken_over`. When a session is closed
  under an attached client, the reason is `closed`.

### 4. Output: numbered bytes with flow control

Every output byte has an offset that starts at 0 and only grows. The daemon keeps the newest 1 MiB
of each session in a ring buffer and sends from it; there is no second copy per client.

- **Attached.** The daemon sends up to 256 KiB that the client has not acknowledged, and 512 KiB
  over all sessions of one connection. The second limit keeps the connection below the thresholds
  above, so output alone never keeps Ctrl-C from being read. When the client falls behind, the daemon stops reading the PTY
  and the program waits, as it does over plain SSH.
- **Stalled.** After 10 seconds with a full window and no acknowledgement, the daemon reads again
  and the ring drops its oldest bytes. A dead connection cannot hold up a build. If the client
  comes back on the same attachment and has missed dropped bytes, it gets a full replay (section 6).
- **Shared room.** The sessions of one connection send in turn, one event of at most 48 KiB at a
  time, and the one that sent longest ago goes first. Two busy terminals cannot keep a third silent,
  whatever they have waiting and in whichever order the client acknowledges. A session that lost
  output only because the others held all the room gets its replay when its turn comes.
- **Behind other traffic.** Output waits while the connection still has much unsent data, such as a
  transcript page, so that a terminal never makes the daemon drop its client. While large answers
  of Git, search or Atlas wait, output and answers take turns: up to 64 KiB of it before each.
  Requests then wait too once about 1 MiB is unread, but input to an open terminal does not,
  until the daemon stops reading altogether ("A client that reads slowly" in
  docs/daemon-architecture.md).
- **Detached.** The daemon always reads, and the ring keeps the newest 1 MiB.
- **Fairness.** The first output after a pause is sent at once. Sustained output is read at most
  128 KiB every 10 ms over all sessions, so `yes` cannot starve agent turns.

### 5. Input: in order, never repeated

`pty.write` carries the offset of its first byte. The daemon accepts only the next expected offset
and otherwise answers `input_gap` with the expected one. A refused piece in the middle of a paste
therefore cannot be skipped.

After a reconnect, `pty.attach` returns the expected offset. **The client drops input that the
daemon did not take and never sends it again by itself**: an Enter must not run a command a minute
later. The window takes no input while disconnected.

**A paste can be cut short.** The app writes a bracketed paste as a start marker, the text and an
end marker. If the connection is lost between them, the shell takes every later key as pasted text,
and an app that restarted does not remember the paste. So the daemon follows the markers in the
input it accepted, and `pty.attach` returns `paste_open`. The client then sends only the end
marker, before any other input. It does not send the rest of the text. The part that arrived stays
on the prompt, where the user can see it and nothing has run.

### 6. Reconnecting

**The client still has its parser, and its offset is in the ring.** It gets the bytes it missed and
nothing else.

**Otherwise** (the app restarted, or the ring moved on), it gets a full replay: a
`pty.output` event with `reset: true`, then the ring from its start. A byte stream cannot normally start in the middle, so:

- The replay begins at the first boundary between characters and escape sequences in the ring. If a
  single sequence, such as a large OSC 52 copy, fills the whole ring, the replay waits for its end.
  A client that still has its parser reads on inside the sequence.
- A small state machine reads the dropped bytes and records what was in force: alternate screen,
  cursor keys, keypad, autowrap, cursor visibility and style, mouse, focus, bracketed paste, the
  title, and the last working directory (OSC 7). The replay begins with a short prologue that sets
  them. A title or directory above 4 KiB is not kept.
- The ring also records size changes, and output events carry the grid that their bytes were
  written for.
- If bytes were dropped or the alternate screen is on, the daemon changes the PTY's height by one
  row and back, so that programs such as vim repaint.

The prologue does not carry the colours and text style in force, the scroll region, insert and
origin mode, tab stops, character sets, the saved cursor, an open hyperlink, a changed palette or
the separate cursor blink mode. So colour or text can be wrong at the top of the oldest history.
The repaint covers the current screen of a full-screen program that handles a resize.
A message that such a program shows once, such as vim's line after opening a file, is not drawn
again.

**Replies are muted for old output.** Output can contain queries, such as the cursor position, that
a parser answers by typing into the shell. The attach reply gives `live_offset`, and the client
discards its parser's replies for bytes before it. The window also offers no Re-run from the attach
reply until that output has been read, however late its first bytes come: the prompt it shows until
then is an old one.

### 7. The shell and its environment

- **Shell.** The account's login shell from the password database, started as a login shell, with
  `/bin/sh` as the fallback.
- **Environment.** Built from an allowlist, not inherited: `HOME`, `USER`, `LOGNAME`, `SHELL`, a
  default `PATH`, locale, `XDG_RUNTIME_DIR`, `DBUS_SESSION_BUS_ADDRESS`, `TERM=xterm-256color`,
  `COLORTERM` and `TERM_PROGRAM`. The daemon's own settings and any provider key in `daemon.env` do
  not reach the shell through its environment. The user's profile sets the rest.
- **Process state.** Default signal handlers and mask, umask `022` (the daemon sets `077` for
  itself), and no inherited descriptors.
- **sudo.** `faifoengine.service` allows it. The unit in the Pro package sets
  `NoNewPrivileges=true`, under which sudo cannot work. `pty.open` reports this as
  `no_new_privileges`, so the window can say why. This decision does not change that unit.
- **Profiles ([#609](https://github.com/ketvietlab/faifocode/issues/609)).** Colours, cursor and
  scrollback limit belong to the window and apply to a host's terminal too. A profile's command and
  environment additions are not sent with `pty.open`: they were written for This Mac.
- **Shell integration ([#602](https://github.com/ketvietlab/faifocode/issues/602)).** The app loads
  its scripts from its own disk, which the host cannot read. The daemon carries the same files
  and loads them on the host without editing the user's files. `pty.open` asks for them with
  `shell_integration`, which follows the app's setting, and the reply's `shell_integration` is what
  was loaded: `bash`, `zsh`, `fish` or `none`. The marks are ordinary output.
  - `shellStartFor()` and the scripts are a small target of their own, `faifocode_shell_integration`,
    so that the daemon does not link the terminal.
  - `ZDOTDIR` is an argument of that function. Read from the process environment, it would be the
    daemon's and not the user's.

### 8. Lifetime and limits

A session ends when the shell exits, on `pty.close`, or when the daemon stops. Losing the
connection never ends it.

**Ending cleans up.**

1. The daemon sends SIGHUP to every process in the terminal's session, and SIGCONT so that stopped
   jobs receive it.
2. After 2 seconds it sends SIGKILL to those left, except processes that ignore SIGHUP (`SigIgn` in
   `/proc/<pid>/status`). `nohup` sets that, and it is the user's explicit request to keep a
   program running.
3. The shell itself is always ended, and reaped last so that the session id cannot be reused
   meanwhile.

Each signal goes through a pidfd. The daemon opens it first and then checks that the process is
still in the terminal's session, so a reused PID is never hit.
A program that moved to a session of its own (a tmux server, `setsid`) has left the terminal and is
not ended, as when an SSH login closes. `disown` alone does not protect a job.

**After the shell exits,** the output and exit code stay available until `pty.close`, or until
nobody has been attached for 24 hours.

**An idle shell** closes after 24 hours in which nobody was attached and no other process was in
its session. While a program runs there, the session stays open however long that takes. It remains
in `pty.list` and counts towards the 16.

**Updates.** While a shell runs, `daemon.prepare_upgrade` and `daemon.stop_if_idle` answer
`daemon_busy`. The message says that terminals are open and how many, and the reply carries the
number as `open_terminals`. The SSH installer shows that reason. A session whose shell has exited
does not block an update. An update never ends a shell silently. A crash or a
restart of the service does: the window then gets `not_found`, says that the session ended, and
offers a new one. It never opens a shell on This Mac instead.

| What | Limit |
| --- | --- |
| Sessions | 16 for each daemon; when full, the oldest exited one makes room, otherwise `session_limit` |
| Output kept | 1 MiB for each session |
| Size changes kept with the output | 256 for each session; the shortest piece of output between two joins the one before it |
| Output in one event | 48 KiB before base64 |
| Output not acknowledged | 256 KiB for each session, 512 KiB for each connection |
| Input in one request | 64 KiB |
| Input waiting for the program | 256 KiB for each session, then `input_full` |
| Grid | 2 to 1,000 rows, 2 to 2,000 columns |
| Detached, with no program running | 24 hours |

Output and input buffers take at most 20 MiB for all sessions together. Size changes, the title and
the directory add less than 20 KiB for each session.

### 9. What the machine window will need

This is for the desktop change, agreed with the terminal's owners first. Nothing in
`core/src/terminal` changes here.

1. **Choosing the backend.** `PtyProcess` always calls `PtyBackend::create()`. A session needs to
   be given a backend, with today's as the default.
2. **A start that finishes later.** `start()` returns success at once, and `PtyProcess` then emits
   `started`. Over the network, `start()` can only mean "asked", so there is a state for opening.
   The backend gets `started()` and `failed(message)` signals, and `started()` comes once for each
   start. The local backends emit it before `start()` returns, so their behaviour stays the same.
   An `exited` that arrives late from the previous session does not count for the new one.
3. **Connection state.** Running, reconnecting, or ended with a reason. The tab keeps its last
   screen and takes no input while reconnecting. `write()` returns nothing, so the remote backend
   keeps its own bounded queue of input that the daemon has not accepted, and drops it when the
   connection is lost (section 5).
4. **Replay.** For `reset: true`, a way to reset the parser and set its grid. Up to `live_offset`,
   the parser's replies, the bell and `commandFinished` are muted. When only missed bytes arrive,
   replies are muted, but `commandFinished` is still emitted: the command did finish while the
   window was away. Missed bells ring once, at the end. Setting the parser's grid for old output
   must not resize the PTY, and the grid is held to the limits of `pty.resize`. When a command in
   old output started or ended is not known, so it has no duration.
5. **Consumed output.** No new interface. `outputReceived` is a direct connection on one thread, so
   the parser has taken the bytes when `emit` returns, and the remote backend acknowledges them
   then. This becomes a documented contract of `PtyBackend` with a test.
6. **Close or detach.** `stop()` is the only way out today. `PtyBackend` gets `detach()`, which
   calls `stop()` unless a backend overrides it. Closing a tab calls `stop()`. The destructor calls
   `detach()`, so closing the window or quitting leaves the host's shells running, and the next
   window offers the sessions from `pty.list`.
7. **Host paths and links.** The session has a flag that says it runs on another machine
   (`machineName()`). `currentDirectory()` is then a path on that machine, and it is empty when the
   shell names a host, because that can be a further one. With the flag,
   paths and `file://` links do not open on This Mac. An `http` or `https` link still opens when
   the user clicks it, except to `localhost` or a loopback address, which would mean This Mac.
   That covers names under `.localhost` and the unspecified addresses `0.0.0.0` and `::`, however
   the address is written. Names are not looked up.

`DaemonClient` allows 16 requests in flight. Terminal input must not wait behind slow Git requests,
so `pty.*` needs to be outside that limit. A session is not tied to a connection, so the desktop
can also move terminals to a second forwarded connection later without a protocol change.

### 10. How it is checked

- **Daemon tests.** Scope, refusal for Control v2 and agents, limits, flow control, stall, three
  terminals that share one connection's room, a sequence longer than the ring, input offsets, a paste cut short, take-over, replay across a dropped escape sequence, clean-up of
  background processes, and the update refusal. Also that the local token, provider keys and the
  daemon's own variables are not in the shell's environment, and that input and output are not in
  the log or on disk.
- **On a real Linux host.** vim before and after a reconnect, a large output, a connection cut
  during output, and echo latency while another session prints continuously.

## Consequences

- A build or an editor on the host survives network changes and an app restart.
- The daemon gains the ability to start and write to shells, on the owner's socket only. Any
  program that can read the local token can use it. That token already allows file writes and
  starting agents.
- Shells share the daemon's service. A service restart ends them, and with systemd's default
  `OOMPolicy`, a program killed for lack of memory stops the service too. Agent jobs outside their
  own control group already have this risk.
- Terminal output shares one SSH connection with Chat. A large transcript page can delay an echoed
  key on a slow link.
- `docs/daemon-architecture.md` and `docs/ssh-transport.md` gain the protocol when it is built.

## Alternatives considered

- **Run `ssh -t` in the app's local PTY.** No daemon work. The shell dies with the connection
  unless the host has tmux, every tab signs in again, and the tunnel's host key checks would have
  to be repeated for it.
- **A helper process for each terminal.** Shells could survive a daemon crash or update. The
  service stops its whole control group, so helpers would also need their own systemd scope, which
  hosts without a user systemd do not have. The protocol does not say who holds the PTY, so this
  can be added later.
- **Parse the screen in the daemon and send its state.** Reconnecting would be exact. It adds a
  second parser that reads every byte of untrusted output in the daemon, and the desktop would need
  another source of history, search and selection. It is the next step if the prologue and repaint
  prove insufficient.
- **Extend `terminal.watch/1`.** It has no input and may skip frames, both on purpose.
- **No flow control, only the ring.** Simpler, but a fast program on a slow link would keep
  outrunning the ring, and the screen would keep resetting.
