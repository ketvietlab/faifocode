# FaifoTerm offers Secure Keyboard Entry on macOS

Status: accepted
Date: 2026-12-22

## Context

People type passwords, tokens and commands into a terminal. On macOS another app of the same
user that has been granted input access can watch those keys. macOS Terminal has a menu item
that prevents it with secure event input; FaifoTerm had none (#615).

Secure event input belongs to the login session, not to one window. macOS counts the calls: an
enable without its disable leaves the whole session in secure input.

## Decision

- **Off by default, remembered.** "Secure Keyboard Entry" is a checked item in the FaifoTerm
  application menu, saved as `terminal/secureKeyboardEntry`. While it is on, every FaifoTerm
  window shows a labelled lock beside its tabs, which opens the help.
- **Held only while a terminal window is active.** `SecureKeyboardEntry`
  (`core/src/terminal_app`) is the only caller. It takes secure input when the choice is on, the
  application is active and the focused window is a `TerminalWindow`. It releases it when
  another app, a dialog, a file panel or the Settings window takes over, when the window or the
  app hides, and when it quits. What is typed into Settings, such as a profile's environment, is
  therefore not covered. Panes belong to their window: splitting, moving between panes, zooming
  and closing a pane while others remain neither release nor retake it.
- **One flag, not a counter.** The class remembers whether it holds secure input and calls the
  system only when that changes, so repeated activations cannot stack. A refused enable is not
  paid back; a refused disable is tried again on the next change. After `aboutToQuit` it takes
  nothing more.
- **The system calls are passed in.** Tests count fake calls and never put the machine that
  runs them in secure input.
- **A refusal is visible.** If macOS refuses, the lock goes away and a message says so.
- **macOS and the standalone app only.** Linux has no call that gives the same promise, so the
  items are not created there. The embedded panel of FaifoText and FaifoCode does not have it.

## Consequences

- Screen-control and text-expansion tools cannot type into the terminal while it is on. The
  help says so.
- An input method that is a macOS input source works through the text input system. A tool that
  watches the keyboard with an event tap does not see the keys, so its composing may stop.
- FaifoComputer already refuses `type` and `key` during secure input (ADR 0030). Its Esc
  event tap does not see keys either, so while FaifoTerm holds secure input and is in front,
  stop a computer use turn from FaifoCode instead of with Esc.
- AppleScript is not keyboard input. An app that macOS lets control FaifoTerm can still read a tab
  and run a command in it ([automation](2026-12-23-terminal-automation.md)). The help says so.
- It protects the keyboard only. Text on screen, scrollback, the clipboard and the shell's own
  history are as visible as before, and so is input to a process that already controls the shell.
- A crash or a kill runs no release, so this design covers only a normal exit. On macOS 27.2.1
  the system dropped secure input by itself when the process was killed.
