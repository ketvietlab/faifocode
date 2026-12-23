# FaifoTerm saves its windows and their text on this computer

Status: accepted
Date: 2026-12-23

## Context

FaifoTerm opens the windows that were open when it last ran (#613), and shows what their
terminals held above a new shell. That text can contain passwords, tokens and customer data, and it
was never in a file before. Saving it must not slow down output, must not keep what the user
deleted, and must never prevent the app from starting.

## Decision

- **It is on by default, and one checkbox turns it off**: "Reopen windows when FaifoTerm starts" in
  Settings (`terminal/resume`). Each profile also has "Restore scrollback" (`restoreScrollback`).
  Turning either one off deletes the text it covers at once.
- **Only text and marks are saved.** Colours, the running program, its environment and the shell's
  state are not. Text that a program printed as hidden (SGR 8) is saved as blanks. While a program
  uses the alternate screen, the shell's screen behind it is saved.
- **Every pane gets a new shell** in its saved folder. Nothing that ran before is run again. A pane
  that ran a file from Finder opens as a plain shell.
- **Restored text is text.** Control characters in the file are removed before it is printed, so an
  edited file cannot send the terminal a sequence. Restored lines belong to no command and report
  none as finished.

### Files

The folder `resume` in FaifoTerm's application data folder holds:

| File | Content |
| --- | --- |
| `windows.json` | `"version": 1` and the windows in the [layout format](2026-12-23-terminal-window-layout-format.md) |
| `<uuid>.json` | One pane: `{"version": 1, "lines": ["…"], "marks": [{"row": 0}]}` |
| `restoring` | Exists while the saved windows are being opened |

A pane in `windows.json` names its text with `"session": {"text": "<uuid>"}`. A name that is not a
UUID never becomes a path, and of two panes with the same one only the first gets it.

- The folder is 0700 and each file 0600, set before the first byte of text is written. `QSaveFile`
  replaces a file only when the new one is complete.
- One pane has up to 1 MiB, all panes 32 MiB, and `windows.json` 8 MiB. The newest lines stay.
- Time Machine leaves the folder out, because a backup would keep text that was deleted here.
- `resume.lock`, beside the folder, belongs to the first FaifoTerm process. Another one neither
  restores nor saves.

### When it is written

- The arrangement: 3 seconds after a window, tab or pane is opened, closed, moved or renamed, and
  when a window closes.
- Everything: before the app quits, and every 5 minutes for a crash. The snapshot uses one very
  coarse timer for the whole app, skips panes that did not change, and writes at most one pane in
  a turn of the event loop.
- **Output never causes a write.** It only raises a counter.
- Menu, Dock, logout and an update all reach the quit event, where FaifoTerm saves before the first
  window closes. If a window refuses to close, saving goes on with the windows that are
  left; if none is left, what was saved stays until a window opens.
- Closing the last window means that nothing opens the next time, and deletes the files.

### When it is deleted

Clear Scrollback, Clear to Previous Mark, Restart Session, `ESC[3J` from a program (`clear`), and
closing the pane delete its file at once. The next snapshot saves what the pane shows then. A
process checks the setting before and after each write, so turning Resume off in another FaifoTerm
process also ends with the folder deleted. At startup the process that has the lock deletes texts
that no pane names and files a crash left half written.

### Damage

- A damaged or oversized file is skipped and deleted, and one notice says so. The app opens. Unlike
  `window-groups.json`, **no copy is kept**: the user made the groups, but the text is a cache
  that may hold secrets, and a copy would outlive its deletion.
- A newer version's `windows.json` is neither read nor written. Turning Resume off still deletes it.
- When `restoring` is still there at startup, the last start ended within 10 seconds of opening the
  windows. FaifoTerm then opens a plain window and asks whether to reopen or discard them, and writes
  nothing before the answer.
- When a write fails, the old file stays, one notice says so, and the next snapshot tries again.

### Order at startup

Saved windows first, otherwise the startup window group, otherwise a new window. A file or folder
FaifoTerm was started with opens in its own window in front of the saved ones.

## Consequences

- Deletion is ordinary deletion; the bytes are not overwritten on the disk. Other programs of the
  same user can read the files. Neither is encrypted.
- A crash loses up to 5 minutes of text, and up to 3 seconds of changes to the windows.
- Secure Keyboard Entry protects typing, not output. Text shown while it is on is saved.
- A deleted profile becomes the default one, whose "Restore scrollback" then decides.
