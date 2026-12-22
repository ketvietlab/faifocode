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
- Secure Keyboard Entry: the item in the application menu, the labelled lock that
  leads the tab strip's actions while it is on, and the help it opens. The mock
  only shows the look and never turns on the system's secure input;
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
FaifoTermMock --demo --dark --secure --app-menu --screenshot=secure.png
FaifoTermMock --cwd=<folder> --zoom=1.25
```

`--demo` runs `demo/demo.sh` (ANSI colours, a Git summary and a test run) in
the first tab. `--app-menu` draws the application menu into the capture with the
kit, because macOS draws the real one outside the window. The prompt and tab titles come from your own shell, so captures
show your user and host name: do not commit them.

The shipped terminal now takes its font family and its 16 ANSI colours from the
Faifo Qt kit (`terminal-ansi-0` … `terminal-ansi-15`), so the mock no longer works
around either. Since #146 the shipped `TerminalWindow` is a port of this mock's
window; a change to one belongs in the other.
