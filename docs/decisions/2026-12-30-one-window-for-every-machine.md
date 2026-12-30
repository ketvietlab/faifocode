# One window and one sidebar hold every machine

Status: accepted when the owner merges the plan that adds this record
Date: 2026-12-30

Replaces "A window belongs to one machine" of [ADR 0144](0144-machine-windows.md). The rest of that
record stays: every surface reads its own machine, nothing falls back to this computer, and each
operation runs on the machine's daemon. Also replaces the machine picker of
[ADR 0119](0119-remote-machine-composition.md) and the note about machines without a window in
[Attention](2026-12-22-desktop-attention.md). The requirements are in
[specification 003](../../specs/003-one-window-all-machines/spec.md).

## Context

A Linux machine reached over SSH opens in its own window, picked from a dropdown in the sidebar.
Someone with two machines works in three windows. To see what runs on a machine they first find its
window, and the dropdown hides that the machine exists. The owner asked for one window and one
sidebar, flat, without a dropdown, for SSH now and for the relay later.

What the code does today:

- `MainWindow` is the whole workbench of one machine: documents, Explorer, Git, terminals, Atlas and
  conversations. It is about 24,000 lines and is bound to its machine for life.
- It already feeds the sidebar itself, for this computer and for an SSH machine, with the same rows.
- An SSH machine has one connection, with one set of watches. Two workbenches on it would replace
  what the other one watches.
- A relay machine has no full workbench. `MachineWorkspaceView` shows its conversations.

A trial with the real workbench put four of them in one window and switched between them. Switching
took 5 to 10 ms, and each machine needed 28 to 37 MB before it was first shown. The figures, the
limits of the trial and the macOS menu fault it found are in the
[findings](../../specs/003-one-window-all-machines/research.md).

## Decision

### 1. The window holds one workbench for each machine

A new window class owns what belongs to a window: the sidebar, the menu bar, the title, the size,
full screen, the compact layout and the window buttons. Its content is a stack with one workbench
for each machine. `MainWindow` becomes that workbench and stays bound to one machine. Only one
workbench is in front.

- This computer's workbench is there from the start. An SSH machine gets its own when it first
  connects, behind the one in front.
- A workbench keeps its state while another is in front: conversation, view, tabs, unsaved text,
  scroll position and running terminals.
- A workbench reaches the window only through the [contract](../../specs/003-one-window-all-machines/contracts/window-and-workbench.md).
  What it sets while behind waits until it is in front.
- A workbench behind takes no shortcut, no menu command and no focus, and opens no dialog by itself.

### 2. The sidebar lists every machine, flat

Each machine is a heading over its repositories: this computer first, then the others in the order
of Connections. There is no dropdown and no machine that is "selected". Opening a conversation, a
team or a repository brings its machine's workbench to the front.

- The heading names the machine, says how it is reached and, when it is not connected, why and what
  to press. Repositories keep the columns and look they have today.
- A heading folds. What waits for the user is counted on it while it is folded.
- Folds, order and expanded teams are kept for each machine. This computer keeps its saved ones.
- The filter searches every machine. A repository cannot be dragged to another machine.
- The selected row under its heading and the window title say which machine is in front. The
  conversation header has no label for it.

### 3. Every machine stands on its own

ADR 0119's states apply to a machine's heading, rows and workbench, not to the window. While one
machine reconnects or is offline, the others keep working. Its last rows stay, dimmed and read-only.

### 4. New Window stays, and an SSH machine is open in one window

New Window opens another window with this computer's workbench and the same list of machines. An SSH
machine has one connection, so one window has its workbench and lists its repositories. The other
windows show its heading with "In another window" and Show, which brings that window forward. When
that window closes, the most recently used one takes the machine over.

### 5. A relay machine is in the same list

It gets the same heading and rows, and opens in `MachineWorkspaceView` as today. The full workbench
over the relay needs operations the relay does not carry yet, and its own round.

## Consequences

- One place shows what runs everywhere, and opening it takes one click.
- Code that called `window()`, `setWindowTitle`, `menuBar()` or the sidebar from the workbench goes
  through the contract. A test keeps new direct calls out.
- On macOS the workbench's own menu bar is not native. The window's menu bar shows the actions of
  the workbench in front.
- The app holds one workbench for each connected SSH machine. The plan sets limits and measures them.
- Lite is unchanged. Nothing changes in the daemon or in a protocol, so an older FaifoEngine on a
  machine works as before.

## Alternatives considered

- **Keep a window for each machine and only flatten the picker.** The machines would be easier to
  see, but the user would still work in several windows.
- **Split the workbench into small parts that each switch machines.** The cleanest result, but it
  rewrites about 24,000 lines before anything improves. The contract leaves that way open.
- **Point the one workbench at another machine.** ADR 0144 rejected it: every surface would have to
  drop and rebuild its state, and one that forgets would show or change the wrong machine's files.
- **Mix the repositories of all machines in one list.** Tried in the mock. The machine's name then
  has to stand beside every repository and cuts its name to a few letters. Two repositories of the
  same name are hard to tell apart, and the state of a machine has no place.
- **A second connection for each further window.** It would ask to sign in again and double the
  watches, for a rare need. It can be added later without changing the rest.
