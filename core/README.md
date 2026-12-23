# FaifoText editor

<p align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="assets/brand/faifocode-lockup-dark.png">
    <img src="assets/brand/faifocode-lockup-light.png" alt="FaifoText" height="72">
  </picture>
</p>

`core/` is the fast, lightweight, cross-platform editor shared by both editions
(ADR 0029). Built alone it is **FaifoText**, the Lite edition and the default
editor on Lampion. FaifoCode builds on the same editor with its own modules.

The first milestone deliberately stays small: reliable file editing, tabs,
UTF-8, syntax lexing, and a native desktop experience without a browser runtime.

## Stack

- C++20
- Qt 6 Widgets
- Scintilla editing engine
- Lexilla syntax lexers
- CMake

Scintilla, Lexilla, and libvterm are fetched automatically at configure time and
pinned to known revisions. Porto Faifo Sans and Porto Faifo Mono are bundled for the
application chrome and source text.

## Prerequisites

- CMake 3.24+
- Ninja
- Qt 6.8+ with `Core5Compat`, `Svg`, `SvgWidgets`, and `PrintSupport`
- A C++20 compiler
- Optional: `sccache` or `ccache` for persistent local compiler caching

On macOS with Homebrew:

```sh
brew install cmake ninja qt qt5compat
export QT_ROOT="$(brew --prefix qt)"
```

## Build and test

From the repository root:

```sh
cmake --preset lite-dev
cmake --build --preset lite-dev
ctest --preset lite-dev
```

All presets share downloaded sources through `.cache/fetchcontent`. CMake uses
`sccache` or `ccache` automatically when either executable is available. Set
`-DFAIFOCODE_USE_COMPILER_CACHE=OFF` to disable the compiler cache.

Run the development build:

```sh
open "build/lite-dev/core/FaifoText.app"   # macOS
open "build/lite-dev/core/FaifoTerm.app" # FaifoTerm on macOS
./build/lite-dev/core/faifocode             # Linux
build\\lite-dev\\core\\FaifoText.exe        # Windows
```

### FaifoTerm for macOS

macOS builds `FaifoTerm.app` by default alongside the editor; Finder, the
Dock and the menu bar show it as FaifoTerm (ADR 0029), while the file name,
bundle identifier and settings stay. Its icon is the drawing
`assets/brand/faifoterm.svg` (SIL OFL 1.1); `assets/icons/generate-terminal-icon.sh`
renders the `.icns` and window icon from it. It is a
small native terminal app backed by the same PTY, libvterm core, and bounded
scrollback as the embedded panel, with tabs, multiple windows, copy/paste,
search, clear/restart, zoom, full screen, and system/light/dark appearance.
The window is drawn by the Két Qt kit (`faifo::Style`, FaifoCode profile): document
tabs with New tab, Find, Clear scrollback and Restart beside them, Két toasts for
status messages, and terminal colours from Két DS tokens. It keeps the
`appearance/theme` preference.

Each tab has a profile: font, colors, cursor, scrollback, start command, folder,
environment, and whether the tab closes when its shell exits. The built-in
Standard profile follows the app's light or dark appearance.
[Settings](docs/settings.md#faifoterm-profiles) lists every field.

- `Cmd+T` opens a tab and `Cmd+N` a window with the default profile; **File > New
  Tab** and **New Window** list the others.
- `Cmd+D` splits the focused pane to the right and `Cmd+Shift+D` downwards. The new
  pane is its own session, in the folder and with the profile of the one it came
  from. `Cmd+Option+arrow` moves between panes, the line between them can be dragged, and
  `Cmd+Shift+Return` zooms the focused pane to the whole tab and back. Find, Copy,
  Paste, Clear Scrollback, Restart Session and Profile act on the focused pane.
- `Cmd+W` closes the focused pane, and the tab with its last one; `Cmd+Option+W`
  closes the whole tab.
- **Shell > Profile** changes the focused pane's profile; `Cmd+,` manages profiles.
- `Cmd+I` opens the Inspector: the tab's title and the window's, what the title shows,
  and the processes, TTY, shell, size, scrollback and profile of the focused pane.
  [Settings](docs/settings.md#titles-and-the-inspector) describes both.
- `Cmd+Shift+[` / `Cmd+Shift+]` or `Ctrl+Shift+Tab` / `Ctrl+Tab` switch tabs.
- Opening a folder starts a tab in that folder. Opening an executable shell
  script runs it in a new terminal window.
- Set `-DFAIFOCODE_CM_BUILD_TERMINAL_APP=OFF` to omit the bundle.

Input methods see the text typed since the shell's cursor last moved (an arrow,
Tab, Enter, a click or a paste ends it) as the text before the cursor. When one
rewrites part of it, as Vietnamese Telex/VNI do for tone marks, the terminal
sends backspaces and the new text, so the shell and its completion see each
letter as it is typed. Composition an input method keeps marked is drawn
underlined over cleared cells.

For self-contained macOS Release bundles with the required Qt frameworks, install
FaifoText and FaifoTerm to a staging directory after building:

```sh
cmake --preset release
cmake --build --preset release
cmake --install build/release --prefix dist
open "dist/FaifoText.app"
open "dist/FaifoTerm.app"
```

Signing and notarization still belong to the downstream distribution pipeline.

FaifoText registers as an alternate editor for plain text, Markdown, source code,
scripts, JSON, XML, YAML, CSS, CSV and logs, and for files without an extension
(`public.data`; `core/src/app/Info.plist.in`). It never
takes a type over by itself: choose it in Get Info with **Open With** and
**Change All…** to replace TextEdit or another default. Files opened from Finder or
dropped on the Dock icon arrive as `QFileOpenEvent`s, also while FaifoText is running.

macOS does not expose one system-wide "default terminal" setting. The bundle
registers as an alternate handler for `public.shell-script`, so it can be chosen
from Finder with **Open With > Other…**, followed by **Change All…** in Get Info.
Apps with their own terminal preference still need `FaifoTerm` selected
inside that app.

## Use as a CMake dependency

FaifoCode can also be embedded without building its application or tests:

```cmake
set(FAIFOCODE_CM_BUILD_APP OFF CACHE BOOL "" FORCE)
set(FAIFOCODE_CM_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(FAIFOCODE_CM_BUILD_BENCHMARKS OFF CACHE BOOL "" FORCE)
add_subdirectory(vendor/faifocode-cm EXCLUDE_FROM_ALL)

target_link_libraries(my_app PRIVATE
    FaifoCodeCM::core
    FaifoCodeCM::editor
    FaifoCodeCM::git
    FaifoCodeCM::git_ui
    FaifoCodeCM::preview
    FaifoCodeCM::settings_ui
    FaifoCodeCM::terminal
    FaifoCodeCM::ui
    FaifoCodeCM::workspace
)
```

`FaifoCodeCM::terminal` remains the compatibility target for the complete terminal.
Consumers that need a narrower boundary can link `FaifoCodeCM::terminal_core` for
PTY, VT state, input encoding, and bounded scrollback without Qt Widgets, or
`FaifoCodeCM::terminal_ui` for the complete `TerminalView` and `TerminalPanel` UI.

Consumers should pin an immutable release commit or tag. `develop` is the
integration branch; `main` and `cm-v*` tags identify production revisions.

Mermaid blocks in Markdown preview are optional. To enable them, install the
official Mermaid CLI and restart FaifoCode (or edit the document again):

```sh
npm install -g @mermaid-js/mermaid-cli
```

FaifoCode also checks `FAIFOCODE_MMDC` when a custom `mmdc` executable path is needed.

Diagrams look as they do on mermaid.live: the ELK layout, the neo look and the redux
(light) or redux-dark theme, configured in `resources/mermaid/` and described in
`docs/mermaid-theme-review.md`. Qt SVG compatibility adds explicit label fills and hex
stylesheet colours.

## Current capabilities

- Create, open, edit, and atomically save files
- Multiple movable and closable tabs
- Undo, redo, cut, copy, paste, delete, and select all
- Find and replace with next/previous, case, whole-word, and replace-all modes
- Keyboard navigation between tabs
- Unsaved-change protection
- UTF-8 editing
- Scintilla-based editor surface
- Generic syntax highlighting for unknown source files (comments, strings, numbers, and common keywords)
- Language-aware highlighting for C/C++, JavaScript/TypeScript, Python, HTML/XML/PHP,
  CSS, JSON, Markdown, shell, YAML/TOML, SQL, Rust, Java, C#, Go, Swift, Kotlin,
  Ruby, Lua, Dart, Zig, CMake, Makefiles, Dockerfiles, properties, and diffs
- Live native Markdown preview with optional Mermaid diagrams rendered by `mmdc`
- Lazy workspace Explorer that reads directories on demand without indexing
- Single-click file opening plus create, rename, reveal, and move-to-Trash actions
- Read-only Git status with separate staged/working-tree lists and scoped diffs,
  powered by the installed Git CLI
- Styled inline Git diff tabs with line gutters and semantic added/removed colors
- Fast switching between linked Git worktrees without changing branches in place
- Lazy embedded terminal backed by a real PTY and libvterm on macOS and Linux,
  with mouse selection/copy, bounded scrollback search, clear/restart actions,
  bracketed paste, TUI mouse reporting with Shift-to-select, and a core separated
  from its Qt Widgets UI; hiding the panel keeps the shell session alive
- Standalone `FaifoTerm.app` on macOS with lightweight per-tab PTY
  sessions, native menus, multiple windows, Finder folder/script opening, zoom,
  full screen, and optional shell-script file association
- KetJS-inspired compact visual system with matching semantic color tokens
- System, light, and dark appearance modes under `View > Appearance`
- Persistent interface, editor, terminal, and Markdown preview typography under
  `Settings…` (`Ctrl/Cmd+,`), with Save/Cancel theme preview
- Open files passed on the command line
- Open workspace folders from the command line or with `Ctrl/Cmd+K, Ctrl/Cmd+O`
- Open or focus the embedded terminal with Ctrl/Cmd+Backtick and
  Ctrl/Cmd+Shift+Backtick

See [docs/architecture.md](docs/architecture.md) for project boundaries and the
next milestones. See [docs/design-system.md](docs/design-system.md) for the
desktop adaptation of the KetJS visual language.

Performance baselines and the repeatable Release-mode benchmark suite live in
[benchmarks](benchmarks/README.md).

## License

FaifoCode is licensed under the Mozilla Public License 2.0. The full FaifoCode
desktop product, AI features, account and entitlement code, KetRouter
integration, remote sessions, and daemon are developed separately and are not
covered by this repository's license.

Third-party components retain their upstream licenses. See
[docs/licensing.md](docs/licensing.md) and
[THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).
