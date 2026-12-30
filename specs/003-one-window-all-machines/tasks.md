# Tasks: One window and one sidebar for every machine

Each group is one Team task and one PR. See the [plan](plan.md) and the
[contract](contracts/window-and-workbench.md). Keep IDs stable. Team records progress.

## A. The window holds this computer's workbench
<!-- team id=A lane="Developer 1" depends_on=- -->

- [ ] T001 [US2] Move what belongs to a window into its own class, with one workbench inside.
  Covers: FR-010/AS-013
  Accept: Title, size, full screen, the compact window, distraction free, window buttons, sidebar width, zoom and themes behave as before, and a restart restores the last workspace from the settings that a present version saved.
  Accept: The workbench reaches the window only through the contract. A test fails when a file outside a short, listed set calls the window directly.
- [ ] T002 [US2] Show the menus of the workbench in front, and only those.
  Covers: FR-007/AS-009
  Accept: With two workbenches, every action that has a shortcut and every menu entry acts on the one in front only. The test finds the actions itself, so that a new one is covered.
  Accept: On macOS the system menu has all entries after each of 20 switches and its shortcuts work. On Linux and Windows the application menu follows in the same way.
- [ ] T003 [US2] Give every dialog the right parent and moment.
  Covers: FR-010/AS-013
  Accept: Every dialog of the workbench has the window as parent. The PR lists the dialogs that no press opens, and these wait until their workbench is in front. Focus never moves to a workbench behind.
- [ ] T004 [US2] Ask about the unsaved files of every workbench before closing.
  Covers: FR-009/AS-012
  Accept: Closing and quitting ask for each workbench with unsaved files and name its machine when it is not this computer. Cancel at any question closes nothing and loses nothing.
  Verify: Run the window, compact window, editor features, settings, one-band header and Agent Workspace shell tests with new window tests. Build the desktop and compare light and dark screenshots of the present window before and after.

## B. Sidebar sections for each machine
<!-- team id=B lane="Developer 2" depends_on=- -->

- [ ] T005 [US1] Show a flat list of machines with their repositories.
  Covers: FR-001/AS-001, FR-001/AS-007
  Accept: The sidebar gets sections by machine id and shows heading, repositories, teams and conversations as in the approved mock, in light, dark and follow system and at every zoom step. With this computer alone it keeps today's rows and columns.
  Accept: Every signal of a row or heading carries the machine id. The last row opens Connections. A heading's add button, menu, fold and full name in a tooltip work by mouse and keyboard and have names for assistive technology.
- [ ] T006 [US1] Keep folds, order and expanded teams for each machine.
  Covers: FR-004/AS-005
  Accept: Two machines with the same repository path fold, order and select on their own, and a drag cannot leave its machine. Settings of this computer from a present version are read unchanged, and those of a machine move with its id and go with the machine.
- [ ] T007 [US1] Filter and move by keyboard over all machines.
  Covers: FR-005/AS-006
  Accept: Matches show under their machine, also when it or the repository is folded, and clearing the filter restores the folds. Arrow keys and Return go through all sections in the order shown.
- [ ] T008 [US3] Show on the heading what is wrong with a machine and what to press.
  Covers: FR-011/AS-014, FR-011/AS-015, FR-011/AS-016
  Accept: Connecting, reconnecting, offline with its time, update needed and open in another window look as in the mock, with the right button, and never cut the text at the default width. A folded heading counts what waits in it.
  Verify: Run the sidebar filter, order, move and teams tests and the conversation attention test with new section tests. Build the desktop and compare screenshots of every state with the mock in light and dark, at the least width and at 125% zoom.

## C. The branch under the composer
<!-- team id=C lane="Developer 3" depends_on=- -->

- [ ] T009 [US6] Move the branch button from the header into the composer's row.
  Covers: FR-016/AS-023
  Accept: The button follows the permission on the new-conversation page and in a conversation, shows the branch by today's rules at up to 200 points, and opens the same picker by mouse and keyboard. The header has no branch, and its title and actions use the room.
  Accept: The button is its own QML file built from kit parts. The missing-worktree notice, a relay page's own picker and the header's team and reviewer parts work as before.
- [ ] T010 [US6] Fit the row at every width.
  Covers: FR-017/AS-024
  Accept: In a narrow row the branch keeps its icon and a tooltip with the whole name, and the model's name shortens before anything overlaps. A test measures the row's controls at the least width, beside the Editor, in the compact window and at every zoom step.
- [ ] T024 [US6] Move the schedule button to the left of the permission, as an icon.
  Covers: FR-019/AS-026
  Accept: The row reads attachments, clock, permission, branch. The clock has no text at any width, takes no room when it is hidden, and is shown by today's rules. Its colour, tooltip and accessible name tell no schedule, a set or active one with its next run, and a paused one apart.
  Accept: Mouse and keyboard open the first-message popover or the menu of an existing schedule, inside the window at the least width. Setting, changing, pausing and sending work as before.
- [ ] T011 [US6] Show a branch that cannot be chosen.
  Covers: FR-018/AS-025
  Accept: A leader with an integration branch sees the name without an arrow, cannot press it, and finds today's explanation in the tooltip and for assistive technology.
  Verify: Run the one-band header, team header, Agent Workspace rendering and shell, compact window, composer schedule and worktree picker tests, changed where the branch moved. Build the desktop, compare light and dark screenshots with the mock, and update docs/agent-workspace.md.

## D. SSH machines in the shared window
<!-- team id=D lane="Developer 1" depends_on=A,B -->

- [ ] T012 [US1] Give a machine its workbench and section when it connects.
  Covers: FR-001/AS-004
  Accept: Connecting adds the section and builds the workbench behind the one in front, one machine at a time and never during a press or drag. No window opens and the focus stays. A machine that was offline at launch has its heading and Connect.
- [ ] T013 [US1] Open an item of any machine in place and keep the others as they were.
  Covers: FR-002/AS-002, FR-003/AS-003
  Accept: One press shows the item with its machine's Chat, Editor and Git, the row is selected under its machine, and the window title names the machine. The conversation header gets no machine label. After 50 switches over three machines, conversation, view, tabs, unsaved text, scroll position and terminal are unchanged on each.
- [ ] T014 [US3] Keep a lost connection to its own machine.
  Covers: FR-011/AS-014, FR-012/AS-015
  Accept: While one stand-in machine is cut off, its page is read-only with the reason, and this computer and a second machine finish a turn, a save and a Git refresh. A watcher sees no file or process of this computer used for the machine that is away.
  Accept: Connect and Update on the heading do what they do in Connections, and the last rows stay until the app quits.
- [ ] T015 [US3] Follow an id change and settle files before a removal.
  Covers: FR-013/AS-017, FR-013/AS-018
  Accept: After the host key is verified there is one section and one workbench, with order, folds, conversation and unsaved text kept. Removing a machine asks about unsaved files first. Cancel keeps the machine connected, and the backend is deleted only after its workbench is gone.
- [ ] T016 [US2] Bring the right machine forward for every other way in.
  Covers: FR-008/AS-010, FR-008/AS-011
  Accept: Attention, notifications, links between conversations, Schedules and the team page open the item on the machine it names, also when it was behind or its section was folded. A folder or file from the system or another process opens on this computer.
- [ ] T017 [US4] Keep an SSH machine in one window at a time.
  Covers: FR-014/AS-019, FR-014/AS-020
  Accept: A second window names the machine with "In another window" and Show. When the window that has it closes, the one used last takes it over, after the question about unsaved files. The stand-in machine sees one connection and one set of watches throughout.
  Verify: Run the machine window, machine end-to-end, machine terminal, machine services, conversation attention and window tests, rewritten where they expected a window for each machine. Build the desktop and compare screenshots of connected, reconnecting, offline and second-window states with the mock.

## E. Relay machines in the list
<!-- team id=E lane="Developer 2" depends_on=D -->

- [ ] T018 [US5] Give each relay machine a section.
  Covers: FR-015/AS-021, FR-015/AS-022
  Accept: Every relay machine lists its repositories and conversations at the same time as the others, from its own catalog, and opens a conversation in today's view with its composer, approvals and worktree picker. Reconnecting and offline look as for an SSH machine.
  Accept: A machine with both routes has one section with the route in use. When the route changes, order, folds and heading stay.
- [ ] T019 [US1] Remove the dropdown and what only it needed.
  Covers: FR-001/AS-001
  Accept: The machine picker, its notice, its icons and the code that selected a machine are gone, with the tests and selectors that only served them. Every machine that the picker could reach is in the list.
  Verify: Run the machine composition, machine conversation, machine catalog, sidebar and remote control view tests. Build the desktop, and search the desktop and its tests for the removed names.

## F. Prove it as a whole
<!-- team id=F lane="Developer 4" depends_on=C,E -->

- [ ] T020 [US1] Test one window with several machines from end to end.
  Covers: FR-002/AS-002, FR-003/AS-003
  Accept: One test with real local engines in place of SSH machines connects two of them, works on three machines in turn, cuts one off and brings it back, opens a second window, quits with unsaved files and starts again. It uses no provider quota.
- [ ] T021 [US1] Measure switching, memory and idle work.
  Covers: FR-006/AS-008
  Accept: The evidence names the commit, machine and method and compares a Release build with the plan's limits, for this computer alone and with four machines. A missed limit is reported to the leader with its cause.
- [ ] T022 [US2] Check the window on Linux and Windows.
  Covers: FR-007/AS-009, FR-010/AS-013
  Accept: On each system the application menu, shortcuts, window buttons, full screen, compact window, dialogs and opening a folder from another process work with two machines, with screenshots or test output as evidence.
- [ ] T023 [US1] Bring the documentation up to date.
  Covers: FR-001/AS-001
  Accept: Every document and decision that describes a window for each machine, the dropdown or the branch in the header says what the app does now, found by a search whose terms the PR lists. Project status and testing name the new tests.
  Verify: Run the new end-to-end test three times in a row on macOS and once on Linux, and the sidebar, window and machine tests on the merged tree. Check the links of the changed documents.
