# FaifoTerm · Qt mock

FaifoTerm restyled with the
[Faifo Qt kit](https://github.com/ketvietlab/faifo-qt) Widgets
([ADR 0034](../../docs/decisions/0034-terminal-mock.md)). Unlike `mockups/qt`
it runs a real shell: it links the shipped terminal from `core/`
(`FaifoCodeCM::terminal_ui`: `PtyProcess`, `TerminalSession`, `TerminalView`,
`TerminalTab` and the theme they draw with) and only the window around it
belongs to the mock. It is independent of the FaifoCode
desktop mock and of the Lite and Pro builds.

What the mock owns:

- the window: the menus and shortcuts of `core/src/terminal_app/TerminalWindow`,
  document tabs drawn by `faifo::Style`, and the embedded panel's New tab, Find,
  Clear scrollback and Restart actions on the tab strip;
- colours: the terminal roles come from Két Design System tokens (`text-main`
  on `page-bg`, `accent` cursor, `accent-muted` selection, `warning` matches);
- type: Porto Faifo Mono at 14 px on a 22 px line (the app's actual size),
  Porto Faifo Sans for the chrome; status messages are Két toasts.
- split panes (#611): View > Split Right, Split Down, Select Pane and Zoom Pane, and File > Close
  Pane. The panes themselves are the app's (`core/src/terminal_app/panes`): an accent frame marks the
  focused one, and while a pane is zoomed the tab strip offers **Show all panes**;
- Secure Keyboard Entry: the item in the application menu, the labelled lock in
  the tab strip while it is on, after **Show all panes**, and the help it opens. The mock
  only shows the look and never turns on the system's secure input;
- command notices (#605): the badge on a tab, the mark on an unfocused pane, the badge beside **Show all
  panes** and Shell > Command Notifications… are the app's (`core/src/terminal/notice`). The mock
  installs no notifier, so it never sends a system notification;
- profiles (#609): `ProfilesWindow` is FaifoTerm's Settings window, with the profile list, the
  selected profile's form and its preview; File > New Window and New Tab list the profiles and
  Shell > Profile changes the current tab's. The mock keeps its profiles in memory. A tab holds
  the profile's id, so renaming or reordering keeps it. The shipped view draws a blinking block
  cursor only, so another cursor shape shows in the preview but not in the mock's tabs;
- links (#607): hold Cmd over a file name, a web address or text a program linked (OSC 8) to
  underline it; a card shows where linked text goes, and Cmd with a right-click offers Open Link and
  Copy Link. All of it is the shipped `core/src/terminal/TerminalLinkPointer`;
- repository tabs (#608): a tab shows `repository · branch`, the folder of a linked worktree in
  parentheses and a dot for uncommitted changes; its tooltip has the full path. A folder outside any
  repository keeps its name and a renamed tab shows only its own title. File > New Tab in Worktree
  lists the repository's worktrees; the tab's context menu adds Copy Path and Reveal in Finder;
- the Inspector (#610): `InspectorWindow` shows the current tab's titles, processes and information,
  with made-up processes; its signals ask first and change only the made-up list;
- window groups (#612): the Window menu saves the open windows as a group, opens one and lists them
  in `GroupsWindow` to rename, delete or open at startup. The groups are made up and stay in memory,
  and opening one only says so. A pane whose saved folder is gone says it above its text;
- Resume (#613): `--resumed` shows a pane as it comes back, its saved text without colours above
  "Session restored" and a new prompt. Settings has "Reopen windows when FaifoTerm starts" below the
  profiles and "Restore scrollback" in each profile. `--resume-notice` shows what a new window says
  when the saved windows did not open. Nothing is saved;
- the app icon: `assets/faifoterm.svg` (Copyright 2026 Két Việt, SIL OFL 1.1,
  licence alongside), the window and About icon. The same icon is meant for Lampion OS.

## Build and run

Qt 6.8 or later with Widgets, Svg, SvgWidgets, Concurrent and Core5Compat
(the components `core/` needs; on macOS, `brew install qt qt5compat`), CMake
3.24 and Ninja. From the repository root:

```sh
cmake -S mockups/terminal -B build/terminal-mock -G Ninja -DCMAKE_PREFIX_PATH="$(brew --prefix qt)"
cmake --build build/terminal-mock
build/terminal-mock/FaifoTermMock.app/Contents/MacOS/FaifoTermMock
```

The mock adds `core/` as a subdirectory with its application, tests and
benchmarks off, and builds only the libraries it links, never the editor. The
terminal and its theme therefore build from core's own target list, and the
kit, libvterm and Porto Faifo come with core's pins
(`core/cmake/Dependencies.cmake`, `core/cmake/BundledFonts.cmake`); a core change
needs no edit here. Sources are fetched into the repository's shared
`.cache/fetchcontent`, so a tree that has built Lite or Pro fetches nothing.
`-DFETCHCONTENT_SOURCE_DIR_FAIFOQT` points at a local kit checkout and
`-DFAIFOCODE_PORTO_FAIFO_SANS_ARCHIVE` and `-DFAIFOCODE_PORTO_FAIFO_MONO_ARCHIVE` at offline
Porto Faifo archives.

## Evidence

```sh
FaifoTermMock --demo --dark --screenshot=dark.png         # sample output, two tabs
FaifoTermMock --demo --light --find=Passed --screenshot=find.png
FaifoTermMock --demo --light --marks --menu=terminalBookmarksMenu --screenshot=bookmarks.png
FaifoTermMock --commands=overview --light --screenshot=commands.png  # see below for the other cases
FaifoTermMock --demo --dark --secure --app-menu --screenshot=secure.png
FaifoTermMock --light --paste-question=lines --screenshot=paste.png   # or control, long, command
FaifoTermMock --cwd=<folder> --zoom=1.25
FaifoTermMock --demo --panes=3 --dark --screenshot=panes.png       # add --zoomed for one pane
FaifoTermMock --demo --panes=3 --attention --screenshot=badges.png # failed, successful, bell
FaifoTermMock --demo --command-notifications --screenshot=notices.png
FaifoTermMock --settings=dev-server --screenshot=settings.png      # add --scroll for its end
FaifoTermMock --demo --profile=dev-server --menu=tabProfileMenu --screenshot=menu.png
FaifoTermMock --demo --save-group=Work --screenshot=save.png      # a name not in use has no question
FaifoTermMock --groups=list --screenshot=groups.png               # or rename, delete, empty
FaifoTermMock --lost-folder=~/projects/old-api --screenshot=lost.png
FaifoTermMock --demo --resumed --marks --screenshot=resumed.png
FaifoTermMock --resume-notice=crashed --screenshot=notice.png     # or damaged
FaifoTermMock --demo --inspector --screenshot=inspector.png       # or --signal=Terminate
```

`--links=<text>` prints sample links and holds Cmd over the one with that text; `--link-menu`
right-clicks it:

```sh
FaifoTermMock --links=main.cpp --screenshot=link.png
FaifoTermMock --links=1190 --dark --screenshot=target.png    # OSC 8: the card shows the target
FaifoTermMock --links=1188 --link-menu --screenshot=menu.png
```

`--menu` also takes `newWindowMenu`, `newTabMenu` and `openGroupMenu`; it draws the menu bar in the window, so the
capture shows where the menus open.

`--paste-question` opens the shipped question before a risky paste
(`core/src/terminal/PasteQuestion`) with sample text; nothing is pasted.

`--commands` runs `demo/commands.sh`, which prints commands with the marks of shell integration, so
the shipped terminal shows them as blocks: `overview` (succeeded, failed and running), `long` (a
block longer than the window), `menu` and `tooltip` (on the failed one), `inexact` (the menu when
the shell did not name the command) and `select` (Select Output). `--menu=terminalCommandMenu`
opens the same items in the Edit menu.

```sh
FaifoTermMock --worktrees --tab=1 --screenshot=tabs.png            # add --tooltip for the full path
FaifoTermMock --worktrees --tab=1 --menu=tabWorktreeMenu --screenshot=tab-menu.png
FaifoTermMock --worktrees --tab=1 --menu=newWorktreeTabMenu --screenshot=file-menu.png
FaifoTermMock --worktrees --tab=2 --panes=3 --zoomed --secure --narrow --screenshot=narrow.png
```

`--worktrees` opens five tabs from fixtures in `MockLocations.cpp`: a main checkout, a linked
worktree with uncommitted changes, one with a long branch name, a folder outside any repository
and a renamed tab. The folders are made up; no Git runs in the mock.

Offscreen, Qt's screen is 800 pixels wide and pushes submenus over their parents. Give it a larger
one with `QT_QPA_PLATFORM=offscreen:configfile=<screens.json>`.

`--demo` runs `demo/demo.sh` (ANSI colours, a Git summary and a test run) in
the first tab. `--marks` adds a mark and two bookmarks to its commands; `--menu` then also takes
`terminalMarksMenu` and `terminalBookmarksMenu`. `--app-menu` draws the application menu into the
capture with the kit, because macOS draws the real one outside the window. The prompt and tab titles
come from your own shell, so captures show your user and host name: do not commit them. For a capture that can be shared, run with
`SHELL=/bin/sh` and a `HOME` whose `.profile` sets `PS1='$ '`.

The shipped terminal now takes its font family and its 16 ANSI colours from the
Faifo Qt kit (`terminal-ansi-0` … `terminal-ansi-15`), so the mock no longer works
around either. Since #146 the shipped `TerminalWindow` is a port of this mock's
window; a change to one belongs in the other.
