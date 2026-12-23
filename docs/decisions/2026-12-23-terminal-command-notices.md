# Badges and notifications for commands that finish out of sight

Status: accepted
Date: 2026-12-23

## Context

People start a long command, go somewhere else and come back too late, or look too often (#605).
Shell integration already reports when a command ended, with its exit code and times
([ADR](2026-12-22-terminal-shell-integration.md)). Those reports come from program output: any
program, or a file shown with `cat`, can print them.

## Decision

- **Where it shows.** A command that ran for at least a set time while its tab was not looked at
  puts a badge on the tab and sends a system notification. A tab is looked at when it is the
  current one, on screen and in the active window. In a split tab that is looked at, a pane
  without the focus gets a mark in its corner and no notification; behind a zoomed pane, the mark
  is beside **Show all panes**. The bell makes a badge only. Going to the tab or the pane removes it.
  The badge is beside the tab's label and its dot for uncommitted changes, and the accessible name
  of the tab says all three.
- **Event driven.** `TerminalAttention` reacts to `commandFinished`, `bellRequested`, focus and
  window activation. It has no timer and asks nothing of the shell. With the setting off, or for a
  short command, it returns before it looks at any widget.
- **A report may only become a mark or a notification.** Nothing is run, opened or sent because of
  one. A click brings its window, tab and pane to the front and does nothing else, and it counts
  only for an id this process made.
- **The command is shown as data**, by the rule tab titles follow (`terminalTitleText()`). One line
  of plain text, at most 120 characters, without control
  and direction characters. It is left out when the terminal had to read it from the screen, since
  it could then hold output. Output is never part of a notification. A Linux service may read the
  text as markup, so it is escaped for those that do.
- **No floods.** The terminal measures the duration itself, so a file full of marks counts as no
  time. Each pane has one notification, which the next replaces, and after three that nobody looked
  at the pane stops sending them until it is visited. The badge keeps following the last result.
- **Each application brings its notifier.** `DesktopNotifier` in `terminal_core` is an interface;
  the application installs one at start. FaifoTerm uses the UserNotifications framework
  (`MacDesktopNotifier`), which asks for permission at the first notification. FaifoText on Linux
  uses `org.freedesktop.Notifications` (`FreedesktopNotifier`), with asynchronous calls only. Tests
  install a fake one, and without any nothing leaves the process.
- **FaifoTerm, and FaifoText on Linux.** FaifoTerm is the terminal on macOS and does not exist on
  Linux, so there the embedded panel has it. The panel has it only where its window asks
  (`TerminalPanel::enableCommandNotices`), which FaifoText does when a notifier is installed. The
  setting appears under the same condition. FaifoCode Pro installs none and is unchanged.

## Consequences

- A command's text can appear on the lock screen and in the system's notification list, as macOS
  and the desktop are set up to show them. Someone who types secrets into commands can choose
  **Badge only**.
- A shell without the integration reports no commands, so only its bell makes a badge.
- A program that forges a start and an end far enough apart can still cause up to three wrong
  notifications per pane before someone looks.
- When the user refuses permission, or the desktop has no notification service, the badges remain
  and no error is shown.
