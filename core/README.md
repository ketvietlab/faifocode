# KétPlus editor core

<p align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="assets/brand/ketplus-lockup-dark.png">
    <img src="assets/brand/ketplus-lockup-light.png" alt="FaifoCode" height="72">
  </picture>
</p>

`core/` is the fast, lightweight, cross-platform editor shared by both editions
(ADR 0029). Built alone it is **FaifoCode** (formerly KétPlus), the Lite edition and the default
editor on Lampion; FaifoCode Pro adds its own modules on top. It was released as
KetPlus CM until version 0.3.6.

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
`-DKETPLUS_USE_COMPILER_CACHE=OFF` to disable the compiler cache.

Run the development build:

```sh
open "build/lite-dev/core/KetPlus CM.app"   # macOS
open "build/lite-dev/core/KetPlus Terminal.app" # standalone terminal on macOS
./build/lite-dev/core/ketplus-cm             # Linux
build\\lite-dev\\core\\KetPlusCM.exe        # Windows
```

### Standalone terminal for macOS

macOS builds `KetPlus Terminal.app` by default alongside the editor; Finder, the
Dock and the menu bar show it as KétPlus Terminal (ADR 0029), while the file name,
bundle identifier and settings stay. Its icon is the drawing
`assets/brand/ketplus-terminal.svg` (SIL OFL 1.1); `assets/icons/generate-terminal-icon.sh`
renders the `.icns` and window icon from it. It is a
small native terminal app backed by the same PTY, libvterm core, and bounded
scrollback as the embedded panel, with tabs, multiple windows, copy/paste,
search, clear/restart, zoom, full screen, and system/light/dark appearance.
The window is drawn by the Két Qt kit (`faifo::Style`, KétPlus profile): document
tabs with New tab, Find, Clear scrollback and Restart beside them, Két toasts for
status messages, and terminal colours from Két DS tokens. It keeps the
`appearance/theme` preference, and `terminal/fontFamily` overrides the profile's
monospace family (Porto Faifo Mono when installed, then the platform's).

- `Cmd+T` opens a tab; `Cmd+W` closes the active tab.
- `Cmd+Shift+[` / `Cmd+Shift+]` or `Ctrl+Shift+Tab` / `Ctrl+Tab` switch tabs.
- Opening a folder starts a tab in that folder. Opening an executable shell
  script runs it in a new terminal window.
- Set `-DKETPLUS_CM_BUILD_TERMINAL_APP=OFF` to omit the bundle.

Input methods see the text typed since the shell's cursor last moved (an arrow,
Tab, Enter, a click or a paste ends it) as the text before the cursor. When one
rewrites part of it, as Vietnamese Telex/VNI do for tone marks, the terminal
sends backspaces and the new text, so the shell and its completion see each
letter as it is typed. Composition an input method keeps marked is drawn
underlined over cleared cells.

For a self-contained Release bundle with the required Qt frameworks, install to
a staging directory after building:

```sh
cmake --preset release
cmake --build --preset release
cmake --install build/release --prefix dist
open "dist/KetPlus Terminal.app"
```

Signing and notarization still belong to the downstream distribution pipeline.

macOS does not expose one system-wide "default terminal" setting. The bundle
registers as an alternate handler for `public.shell-script`, so it can be chosen
from Finder with **Open With > Other…**, followed by **Change All…** in Get Info.
Apps with their own terminal preference still need `KetPlus Terminal` selected
inside that app.

## Use as a CMake dependency

KetPlus CM can also be embedded without building its application or tests:

```cmake
set(KETPLUS_CM_BUILD_APP OFF CACHE BOOL "" FORCE)
set(KETPLUS_CM_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(KETPLUS_CM_BUILD_BENCHMARKS OFF CACHE BOOL "" FORCE)
add_subdirectory(vendor/ketplus-cm EXCLUDE_FROM_ALL)

target_link_libraries(my_app PRIVATE
    KetPlusCM::core
    KetPlusCM::editor
    KetPlusCM::git
    KetPlusCM::git_ui
    KetPlusCM::preview
    KetPlusCM::settings_ui
    KetPlusCM::terminal
    KetPlusCM::ui
    KetPlusCM::workspace
)
```

`KetPlusCM::terminal` remains the compatibility target for the complete terminal.
Consumers that need a narrower boundary can link `KetPlusCM::terminal_core` for
PTY, VT state, input encoding, and bounded scrollback without Qt Widgets, or
`KetPlusCM::terminal_ui` for the complete `TerminalView` and `TerminalPanel` UI.

Consumers should pin an immutable release commit or tag. `develop` is the
integration branch; `main` and `cm-v*` tags identify production revisions.

Mermaid blocks in Markdown preview are optional. To enable them, install the
official Mermaid CLI and restart KetPlus CM (or edit the document again):

```sh
npm install -g @mermaid-js/mermaid-cli
```

KetPlus CM also checks `KETPLUS_MMDC` when a custom `mmdc` executable path is needed.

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
- Standalone `KetPlus Terminal.app` on macOS with lightweight per-tab PTY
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

KetPlus CM is licensed under the Mozilla Public License 2.0. The full KetPlus
desktop product, AI features, account and entitlement code, KetRouter
integration, remote sessions, and daemon are developed separately and are not
covered by this repository's license.

Third-party components retain their upstream licenses. See
[docs/licensing.md](docs/licensing.md) and
[THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).
