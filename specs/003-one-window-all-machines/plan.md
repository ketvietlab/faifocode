# Implementation Plan: One window and one sidebar for every machine

**Feature** 003-one-window-all-machines | [Specification](spec.md) | [Decision](../../docs/decisions/2026-12-30-one-window-for-every-machine.md)

## Summary

A new window class takes over what belongs to a window. Today's `MainWindow`
becomes the workbench of one machine inside it. The sidebar gets one section for
each machine. SSH machines then move from their own windows into the shared one,
relay machines follow, and the dropdown goes. The branch picker moves under the
composer on its own. The [contract](contracts/window-and-workbench.md) is fixed
in this PR, so the window and the sidebar are built at the same time.

## Technical Context

- Desktop only: C++, Qt Widgets and QML in `apps/desktop` and `modules/ai`. No
  change in `core/`, the daemon, a protocol or a dependency.
- The window is a new class with its own files. `MainWindow.cpp` and its parts
  get shorter where calls move to the window, not longer.
- `ActivityBar` hosts one `SidebarRepositoryList` for each machine in one scroll
  area. New parts use Két kit widgets and `faifo::Tokens`, with no new use of
  `ThemePalette` or the compatibility stylesheet.
- `MachineWindows` is replaced by a registry of which window has which machine.
  `LinuxMachines` keeps the connections, and `MachineCatalog` feeds the section
  of a relay machine.
- What was tried beforehand, with figures, is in the [findings](research.md).

## Constitution Check

Checked the [constitution](../../.specify/memory/constitution.md) before and
after design. The owner approves scope with this PR (principle 1). Each
requirement has scenarios and a test without provider quota (2). Tasks use the
existing Team tools (3) and keep their IDs (4). Each PR brings its own evidence,
and no private detail enters the repository (5). Lite is not touched. No
exceptions proposed.

## Project Structure

| PR | Lane | Depends on | Deliverable |
| --- | --- | --- | --- |
| A | Developer 1 | None | The window with this computer's workbench inside, menus, dialogs and closing |
| B | Developer 2 | None | Sidebar sections with headings, states, settings for each machine and the filter |
| C | Developer 3 | None | The branch button under the composer |
| D | Developer 1 | A and B | SSH machines in the shared window, routing, id changes, removal and a second window |
| E | Developer 2 | D | Relay machines in the list, and the end of the dropdown |
| F | Developer 4 | C and E | End-to-end test, measurements, Linux and Windows, documentation |

A, B and C run at the same time. After each merge the app stays usable: A shows
the same window as before, B shows one section, and until E the dropdown lists
relay machines only.

## Quality gates

1. The owner merges this PR, which also accepts the decision record.
2. The [Qt mock](../../mockups/qt/README.md#review-and-worktree-flows) shows every
   state in light and dark, with the [pictures](../../mockups/qt/evidence/one-window-machines/README.md)
   beside it. B, C, D and E build what it shows and compare their screenshots
   with it.
3. Each PR runs the tests of its Verify line and builds what it affects. A and D
   change how windows close and where commands go, so they get an independent
   review. The others follow the team's review policy.
4. F measures a Release build with four machines, a stand-in engine and a long
   conversation on each. Starting limits on the macOS machine of the findings:
   a switch takes 50 ms at the median and 100 ms at most, a machine that was
   never shown adds at most 50 MB and a shown one 130 MB, and a machine behind
   renders no frame in 60 seconds. Linux and Windows are reported.
5. The leader runs the full suite once on integration when every task is done.

## Risks

| Risk | What we do |
| --- | --- |
| A command reaches a machine that is not in front | A test runs every action with a shortcut and every menu entry with two workbenches |
| The macOS menu bar is empty after a switch, as in the trial | The contract fixes the way that worked, and a macOS test reads the system menu after each switch |
| Code still talks to the window directly | A moves the calls, and a test fails on new ones outside a short list |
| A dialog of one machine appears over another one's work | Questions that nobody pressed for wait until their machine is in front. A lists where they come from |
| Unsaved text is lost when a machine goes | The backend is deleted only after the workbench has settled its files |
| Memory grows with many machines | Measured in F. If the limit is missed, the owner decides whether a machine out of use for long may drop its workbench |
| A graphics fault appears only on Linux or Windows | F runs the walkthrough there before the feature is promoted |

## Out of scope

Editor, Git, Terminal and Atlas over the relay, a second connection to one
machine, keeping rows of other machines on disk, dragging between machines, a
search over all conversations, Lite, the phones, and splitting `MainWindow`
further than the window needs.
