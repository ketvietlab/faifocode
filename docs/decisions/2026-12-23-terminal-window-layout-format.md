# FaifoTerm saves windows in one versioned layout format

Status: accepted
Date: 2026-12-23

## Context

A window group (#612) opens a set of FaifoTerm windows again: where each one was, its tabs, panes,
profiles, folders and titles. Resume (#613) needs the same after a restart, and also what the
terminals showed. Two formats would describe the same windows twice and drift apart.

The file outlives the app version that wrote it, can be edited or damaged, and decides how many
shells start and where. People also open it on other screens than the ones it was saved on.

## Decision

- **One format for windows, `TerminalArrangement`** (`core/src/terminal_app/groups`). It has no
  widgets and never asks for the current screens, so tests cover it without a window. Window
  groups store it now; Resume stores the same object in a file of its own.
- **It says how to start, never what ran.** A group holds no output, screen contents, running
  command, history or environment. Opening one starts each pane's profile in its folder. Nothing
  that was typed or running before is run again.
- **The outer file holds the version.** `window-groups.json`, in FaifoTerm's application data
  folder, starts with `"version": 1`. The pane tree inside keeps its own version, because it is
  also used alone.

### Format

```json
{
  "version": 1,
  "startup": "<group id, or empty>",
  "groups": [{
    "id": "<unique>", "name": "Work", "front": 0,
    "windows": [{
      "geometry": {"x": 40, "y": 80, "width": 800, "height": 500},
      "screen": {"name": "Laptop", "x": 0, "y": 25, "width": 1440, "height": 875},
      "state": "normal", "title": "", "currentTab": 0,
      "tabs": [{
        "title": {"custom": "", "show": ["program"]},
        "panes": {
          "version": 1, "focused": 0, "zoomed": false,
          "root": {"share": 1, "directory": "/tmp", "profile": "standard"}
        }
      }]
    }]
  }]
}
```

- `front` and `windows` are the arrangement; `id`, `name` and `startup` belong to groups.
- `geometry` leaves out the frame, and is the size before the window filled the screen. `screen`
  is the area without the menu bar and the Dock. `state` is `normal`, `maximized` or
  `fullScreen`. `show` lists `program`, `folder`, `process`, `arguments` and `size`.
- `directory` is where the shell last said it was, when it reports that and is on this computer,
  and otherwise where the pane started.
- **`session` in a pane belongs to Resume**: `{"text": "<uuid>"}` names the file with its
  scrollback, marks and bookmarks. Window groups never write it, and drop it when they read it. The
  [Resume decision](2026-12-23-terminal-resume-storage.md) has the file's contents and limits.

### Versions

- A reader ignores keys it does not know, and a missing key has a default. A new optional key
  therefore does not change the version.
- The version goes up when an older reader would open something wrong. The new reader keeps
  opening every earlier version. The test holds a version 1 file that must not be edited.
- A file with a higher version is not read and **never written**. FaifoTerm says that a newer
  version saved it, and refuses every change.

### Damage

- Reading is bounded: 8 MiB, 100 groups, 32 windows, 64 tabs in a window, 32 panes in a tab and
  256 panes in a group; names have 80 characters, titles 120, folders 4096. Saving refuses more
  windows, tabs or panes than that instead of cutting them.
- A value that makes no sense is repaired; a window or tab without content is left out. The other
  groups still open.
- When writing would not give the same file back, because of damage, an edit or an unknown key,
  the file is first copied to `window-groups.json.backup`. If the copy fails, nothing is written.
  There is one copy, of the last such file.
- Writing replaces the file only when the new one is complete, and only its owner can read it: it
  names the user's folders. Each change reads the file again first. There is no lock, so two
  FaifoTerm processes changing groups at the same moment can lose one of the changes.

### Opening somewhere else

- `placeTerminalWindow()` takes the screens as values. A window goes to the screen with its saved
  name, at the same place on it, and otherwise to the primary screen. It is moved and shrunk until
  the window and its frame are inside the available area.
- A folder that is gone, or cannot be entered, becomes the home folder, and a notice in the pane
  names it until it is dismissed. A deleted profile becomes the default one.

## Consequences

- Resume reads and writes window layouts with code that is already tested, and adds only the
  `session` part, its own file and its own limits.
- Text size (`Bigger Text`), the selection and the Inspector are not part of a layout.
- Folder names are readable in the file by the user's own programs.
- Screens are matched by name only. Two of the same model are told apart by their position, so
  swapping them can swap their windows.
