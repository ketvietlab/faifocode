# Feature Specification: One window and one sidebar for every machine

**Feature** 003-one-window-all-machines | **Status** Draft | **Date** 2026-12-30

A machine reached over SSH opens in its own window today, picked from a dropdown
in the sidebar. This feature puts every machine in one window and one flat
sidebar. It also moves the branch picker from the conversation header to the row
under the composer. The design is in the [decision](../../docs/decisions/2026-12-30-one-window-for-every-machine.md)
and the pictures are in the [mock's evidence](../../mockups/qt/evidence/one-window-machines/README.md).

## Clarifications

Decided by the owner:

- A machine connected over SSH, and later over the relay, is in the same window
  and the same sidebar. The list is flat, and nothing is chosen from a dropdown.
- The branch picker goes under the composer.
- The conversation header has no label for the machine.
- The schedule button is an icon between the attachments and the permission.

Proposed, and settled when the owner merges this PR:

- Each machine is a heading over its repositories. Mixing the repositories of all
  machines in one list was tried in the mock: the machine's name beside each
  repository cut repository names to a few letters.
- This computer comes first, then the others in the order of Connections. A
  heading folds. It does not select a machine.
- New Window stays. An SSH machine is open in one window at a time, because it
  has one connection. The other windows name it and offer Show.
- A relay machine is in the same list and opens in the view it has today. Editor,
  Git and Terminal over the relay need their own round.
- The branch button stands after the permission button. In a narrow row only its
  icon stays. The compact window, which shows no branch today, gets the icon too.
- Performance is measured in the last deliverable, and the limits are set again
  from those results. A missed limit is brought to the owner and does not hold
  back the other parts.

## User Scenarios & Testing

### User Story 1 - See and open the work of every machine in one place (Priority: P1)

As a user with several machines, I want their repositories and conversations in
one sidebar, so that I see what runs where and open it without looking for a
window. Test independently with this computer and two stand-in SSH machines,
one of which holds a repository of the same name as this computer.

- AS-001 Two SSH machines are connected. The sidebar lists this computer and then each machine by name, with its repositories, teams and conversations below it. There is no dropdown.
- AS-002 I press a conversation of another machine. The same window shows it, with that machine's Chat, Editor and Git. The selected row under its heading and the window title say which machine it is. No window opens.
- AS-003 I go back to the first machine. Its conversation, view, open tabs, unsaved text, scroll position and running terminal are as I left them.
- AS-004 I connect a machine in Connections. Its heading appears in this window with its repositories. What I was reading stays in front.
- AS-005 Two machines have a repository of the same name and path. Folding, ordering or opening one changes nothing in the other. A repository cannot be dragged to another machine.
- AS-006 I type in the sidebar's filter. Matches on every machine stay under their machine's heading, also where it was folded, and the keyboard moves through them in order.
- AS-007 Only this computer is there. The sidebar looks as it does today, with this computer's name as heading and a row that opens Connections. With another machine listed, the row is gone; Connections stays in the button beside the account and in the View menu.
- AS-008 Four machines are connected and three are not in front. Switching feels immediate, and the machines that are not in front draw nothing.

### User Story 2 - Commands reach the machine I am looking at (Priority: P1)

As a user, I want menus, shortcuts and questions to belong to the machine in
front, so that I never change the wrong one. Test independently with a window
that holds two machines and a list of every action that has a shortcut.

- AS-009 I use a menu entry or a shortcut. Only the machine in front acts. After every switch the macOS menu bar, and the application menu on Linux and Windows, has all of its entries.
- AS-010 I open an entry from Attention, a notification or a link in a conversation. The machine it names comes to the front with that item.
- AS-011 The system or another process opens a folder or a file. It opens on this computer, also while another machine is in front.
- AS-012 I close the window or quit while a machine that is not in front has unsaved files. I am asked about them, with the machine's name. Cancel closes nothing.
- AS-013 Full screen, the compact window, the sidebar's width, zoom, themes and reopening the last workspace after a restart work as they do today.

### User Story 3 - Trouble on one machine stays there (Priority: P1)

As a user, I want to see that a machine is away and why, and go on working on the
others. Test independently with a stand-in SSH machine that can be cut off,
refuse, report an old engine and change its host key.

- AS-014 A connected machine drops. Its heading says "Reconnecting…" and its rows dim. Its open conversation can be read but not changed. This computer and the other machines work on.
- AS-015 The machine stays away. Its heading says since when, with Connect. Its last rows stay for as long as the app runs. Nothing of it is read from or written to this computer instead.
- AS-016 The engine on the machine is too old. Its heading says "Update needed", with Update.
- AS-017 A machine's id changes because its host key was verified. Its heading, order, folds, open conversation and unsaved text stay, and it is listed once.
- AS-018 I remove a machine in Connections while it has unsaved files. I am asked first, and Cancel keeps it. After removal its heading goes and this computer comes to the front.

### User Story 4 - Work in a second window (Priority: P2)

As a user with two screens, I want a second window that knows the same machines.
Test independently with two windows and one stand-in SSH machine.

- AS-019 I choose New Window. It lists the same machines. An SSH machine that is open in the first window shows "In another window" and Show, which brings that window forward.
- AS-020 The window that holds an SSH machine closes. The window used last takes the machine over, and the connection never drops.

### User Story 5 - Find a relay machine in the same list (Priority: P2)

As a user, I want a machine reached through the relay in the same place as the
others. Test independently with a stand-in relay machine.

- AS-021 A relay machine is connected. It has a heading marked Relay with its repositories and conversations, and a conversation opens in this window in the view it has today.
- AS-022 A machine is reachable over SSH and over the relay. It is listed once, with the route in use. When the route changes, its heading, folds and order stay.

### User Story 6 - Choose the branch beside the message (Priority: P1)

As a user, I want the branch under the composer, next to the other choices for
the next message. Test independently with the composer at several widths, zoom
steps and roles.

- AS-023 The row under the composer shows the branch after the permission. Pressing it, or choosing it by keyboard, opens the repository and worktree picker. The conversation header no longer shows the branch, and its title gets the room.
- AS-024 The composer is narrow, as beside the Editor or in the compact window. The button keeps its icon and its tooltip has the whole name. Nothing in the row overlaps, at every zoom step.
- AS-025 The conversation leads a team with an integration branch. The button shows the branch without an arrow and cannot be pressed. Its tooltip says why, as the header does today.
- AS-026 A first message can be scheduled, or the conversation has a schedule. The clock is between the attachments button and the permission, as an icon without text. Its colour shows an active schedule, and its tooltip and accessible name say what it does or when it runs next. Pressing it opens today's popover or menu beside it, inside the window.

### Edge Cases

- A machine was offline when the app started: its heading shows the state and Connect, without rows, because conversations of other machines are not stored on this computer.
- A machine connects while I press or drag something: the press lands where I aimed, and the heading is added afterwards.
- Something in a machine that is not in front needs a dialog: it waits until that machine is in front. An approval or a question of an agent is in Attention, as today.
- A machine with a long name: the name is shortened in the middle and the tooltip has all of it.
- A connected machine has no repository: its heading says how to add one.
- The last window closes on macOS: the app keeps running, as today, and the next window lists the machines again.
- A relay conversation has no composer of this kind: its page keeps its own worktree picker.
- A conversation whose worktree is missing keeps today's notice and its button.

## Requirements

### Functional Requirements

- FR-001 [US1] The sidebar lists this computer and every known machine as flat headings in one window, with no dropdown, and adds or removes a heading without changing what is in front. Covers AS-001, AS-004, AS-007.
- FR-002 [US1] Opening an item brings its machine to the front in the same window, and the sidebar's selected row and the window title show which machine it is. Covers AS-002.
- FR-003 [US1] A machine keeps its whole working state while another one is in front. Covers AS-003.
- FR-004 [US1] Folds, order, expanded teams and selection belong to one machine. Covers AS-005.
- FR-005 [US1] The filter and the keyboard cover all machines in the order shown. Covers AS-006.
- FR-006 [US1] A machine that is not in front costs no drawing, and switching stays within the plan's limits. Covers AS-008.
- FR-007 [US2] Menus, shortcuts and focus belong to the machine in front only. Covers AS-009.
- FR-008 [US2] A request that names a machine reaches that machine, and one from the system reaches this computer. Covers AS-010, AS-011.
- FR-009 [US2] No unsaved text of any machine is lost by closing, quitting or cancelling. Covers AS-012.
- FR-010 [US2] What belongs to the window keeps its present behaviour and its saved settings. Covers AS-013.
- FR-011 [US3] A machine's heading, rows and open page show its state, with the action that helps, and other machines are not affected. Covers AS-014, AS-015, AS-016.
- FR-012 [US3] A machine that is away is never replaced by this computer's files, processes or engine. Covers AS-015.
- FR-013 [US3] A machine keeps its place and work when its id changes, and is removed only after its unsaved files are settled. Covers AS-017, AS-018.
- FR-014 [US4] Every window lists every machine, and an SSH machine is open in exactly one of them. Covers AS-019, AS-020.
- FR-015 [US5] A relay machine has a heading in the same list, and a machine with two routes is listed once. Covers AS-021, AS-022.
- FR-016 [US6] The branch is shown and chosen under the composer and no longer in the conversation header. Covers AS-023.
- FR-017 [US6] The composer's row fits every width and zoom step without overlap or a hidden function. Covers AS-024.
- FR-018 [US6] A branch that cannot be chosen is shown as such, with the reason. Covers AS-025.
- FR-019 [US6] The schedule button is an icon between the attachments and the permission, and keeps every function it has today. Covers AS-026.

## Success Criteria

- SC-001 With three machines connected, any listed conversation opens in the same window with one press, and the app never opens a window that was not asked for. FR-001, FR-002, FR-004, FR-005, FR-015.
- SC-002 After 50 switches between machines, a comparison finds conversation, view, tabs, unsaved text, scroll position and terminal unchanged on each. FR-003.
- SC-003 For every action with a shortcut and every menu entry, a test finds that only the machine in front acts. FR-007, FR-008.
- SC-004 In tests that close, quit, cancel and remove with unsaved files on each machine, no text is lost and each question names its machine. FR-009, FR-013.
- SC-005 While a stand-in machine is cut off, this computer and another machine complete a turn, a file save and a Git refresh, and a file watcher sees no access to this computer in place of the machine. FR-011, FR-012.
- SC-006 The existing tests of window, layout and restart pass with this computer alone, and a user's saved sidebar looks the same after the update. FR-010.
- SC-007 The plan's limits for switching, memory and idle work are measured with four machines on macOS, and reported for Linux and Windows. FR-006.
- SC-008 With two windows, a stand-in machine sees one connection and one set of watches at every moment. FR-014.
- SC-009 At the least and greatest composer width, in every zoom step, no two controls of the row overlap and each can be reached by keyboard and named by assistive technology. FR-016, FR-017, FR-018, FR-019.
