# Contract: window, workbench and sidebar

Fixed in this round, so that the window, the sidebar and the machines can be built by different
people. A change goes to the leader first. Names in code may differ where noted; the
responsibilities may not.

## Terms

- **Window**: a new `QMainWindow` subclass in `apps/desktop/src/app`. It owns the sidebar, the menu
  bar, the title, size, full screen, compact layout, window buttons and the stack.
- **Workbench**: today's `MainWindow`, created as a plain widget with the window's stack as parent.
  It is bound to one machine for life. A class rename is not part of this feature.
- **In front**: the one workbench the stack shows. The others are **behind**.
- **Section**: the heading of a machine and its repository list in the sidebar.

## What a workbench asks of the window

The workbench gets an interface to the window (a working name: `WorkbenchHost`) when it is created.
It includes no window header.

| Call | Meaning | Behind |
| --- | --- | --- |
| `show(workbench)` | Bring this workbench, and its window, to the front | Allowed: this is how it comes forward |
| `setTitle`, `setModified`, `setFilePath` | The window's title and document mark | Kept, applied when in front |
| `setMode` | Which sidebar destination is lit | Kept, applied when in front |
| `setCompact`, `setFullScreen`, `setDistractionFree`, `resize` | Change the window | Ignored, with a warning in debug builds |
| `setRepositories(rows)` | The rows of its machine's section | Applied at once |
| `setSelection(row)` | The row that is open in it | Kept: only the workbench in front has a selected row |
| `dialogParent()` | The parent of every dialog | Returns the window |
| `ask(question)` | A dialog that no press of the user opened | Waits until in front |
| `isInFront()`, `frontChanged(bool)` | Whether it is shown | |

The workbench never calls `window()->…`, `setWindowTitle`, `showFullScreen`, `resize`, `raise`,
`activateWindow` or a native window function directly. A test lists the files that may.

## What the window asks of a workbench

| Call | When |
| --- | --- |
| `actions()` of its menu bar | On every change of the workbench in front |
| `confirmClose()` | Before the window closes, the app quits or the machine is removed |
| `openConversation`, `openTeam`, `openRepository`, `openFile` | From the sidebar, Attention, a notification, a link or another process |
| `machineChanged(id, name)` | The machine's id or name changed and the connection is the same one |

## Which workbench gets a request

| Origin | Workbench |
| --- | --- |
| A row or heading of a section, and its menu | The section's machine, brought to the front first when it opens something |
| Rename, archive, fold, pin or a menu that opens nothing | The section's machine, without changing what is in front |
| Settings, account, updates, Connections, the Attention button | The one in front |
| An Attention entry or a notification | The machine it names |
| Menu bar, shortcuts, Quick search, Schedules, New conversation | The one in front |
| A folder or file from the system or from another process | This computer's |

## Menu bar and shortcuts

- A workbench's menu bar is created with `setNativeMenuBar(false)` and stays hidden.
- The window's menu bar has no menus of its own. On each change it clears and adds the menu actions
  of the workbench in front. `AppMenu` on Linux and Windows reads the window's menu bar.
- Shortcuts keep Qt's window context. A hidden workbench does not receive them, which a test proves
  for every action with a shortcut.

## Sections

`ActivityBar` gets the sections in order, and the rows and state of each by machine id. It never
asks a backend.

- A section has: id, name, route (none, SSH, relay), state, reason, since when, whether it can add a
  repository, and its rows.
- States: `connected`, `connecting`, `reconnecting`, `offline`, `update`, `elsewhere` (open in
  another window). `connecting` is shown as `reconnecting` with the text "Connecting…".
- Every signal about a row or heading carries the machine id. No receiver works it out from a path.
- This computer's fold, order, pin and team settings keep their keys. Another machine's are under
  `sidebar/machines/<id>/…`, move when the id changes and go when the machine is removed. Width and
  open state belong to the window.

## Machines

- `LinuxMachines` keeps owning the connections. The windows never connect or disconnect by closing.
- One registry in the app knows which window has a machine's workbench. It creates the workbench when
  the machine first reports `connected`, one at a time, never during a press or a drag.
- The machine id follows `machineId()` of the backend. The same `DaemonClient` under a new id is the
  same workbench and section.
- A removed backend is deleted only after its workbench is gone.
