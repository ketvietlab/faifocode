# Findings before the plan

## How much of the workbench can stay

`MainWindow` is a `QMainWindow` of about 24,000 lines, bound to one machine. It
already builds the sidebar rows of its machine itself, for this computer and for
an SSH machine. A `QMainWindow` can also be a child widget. So the question was
whether several of them can live in one window.

## Trial

A throwaway test put the real workbench in a stack inside another window: this
computer and three SSH machines with a stand-in engine. Built from `c44487c81`
in Debug, on an Apple M6 with 16 GB, macOS 27.2.1 and Qt 6.12.0. The test is not
part of this change.

| What | Without a screen | On a real display |
| --- | --- | --- |
| Create a machine's workbench | 73 to 107 ms | 74 to 116 ms |
| Until its first picture | 92 to 120 ms | 99 to 127 ms |
| Memory for an SSH machine, once shown | About 31 MB | 81 to 107 MB |
| Memory before it is first shown | Not measured | 28 to 37 MB |
| First time it is shown, when created behind | Not measured | 9 to 47 ms, and 22 to 55 MB more |
| Switch between machines, 40 times | 5.7 ms median, 9.5 ms at most | 5.3 ms median, 9.8 ms at most |

- Dialogs and focus work: each workbench names the shared window as its window.
- Three shortcuts were pressed on each of the four machines. Each one reached
  only the workbench in front, 12 times out of 12.
- **The macOS menu bar failed first.** With each workbench keeping a native menu
  bar, the system menu was empty from the first switch on, and its shortcuts did
  nothing. With the workbench's menu bar not native, and the window's own menu
  bar showing the actions of the workbench in front, the menu and its shortcuts
  were right after 6 switches out of 6. The [contract](contracts/window-and-workbench.md)
  requires this way.

Not covered: real conversations, a real engine, typing on a real keyboard,
Linux and Windows, and a Release build. The last deliverable measures these.

## What two windows on one machine would do

An SSH machine has one connection for the whole app, and the workbench sets the
watches on it. A second workbench on the same connection would replace them.
[ADR 0144](../../docs/decisions/0144-machine-windows.md) avoided this with one
window for each machine. Here one window has the machine's workbench and the
others name it.

## Saved sidebar settings

Folds, order, pins and expanded teams are saved by repository path, without the
machine. Today a path that exists on two machines shares its fold. The machine's
id has to be part of the key. This computer keeps the present keys, so an update
changes nothing for it.

## Two ways to draw the list

Both were built in the mock at the sidebar's default width.

| | Machine as heading | One mixed list |
| --- | --- | --- |
| A repository's name | Whole, as today | Cut to a few letters by the machine's name beside it |
| Same repository on two machines | Apart, each under its machine | Next to each other, told apart by a label |
| Reconnecting, offline, update | One line on the heading, with its button | No place, or repeated on every row |
| Add a repository | On the heading of the machine | A question where to add it |

## Branch under the composer

The button is `scopeChip` in the header of the Agent Workspace. The new row
belongs to `AgentComposer.qml`, which both the new-conversation page and the
conversation use. In the mock, a narrow row first let the model's name run over
the branch button. The model's name has to give way: the plan makes it a
criterion.

The app's schedule button stands after the permission with the text "Schedule",
where the branch goes. It becomes an icon before the permission. The icon keeps
the accent colour of an active schedule, which the text no longer supports, and
its popover opens from the button's left edge so it stays off the sidebar.
