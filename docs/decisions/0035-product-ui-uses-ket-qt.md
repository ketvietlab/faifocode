# 0035: Product UI is built from the Két Qt kit

Status: accepted
Date: 2026-11-06

Update (2026-12-04): the kit renamed its names to Faifo (ket-qt decision 0005), and the pin moved
past that change: `namespace faifo`, `Faifo*` types and headers, the QML module `Faifo`, the
`FaifoQt::*` targets, `FAIFOQT_*` options and the `faifoqt` FetchContent name. The kit's
`tools/rename_ket_to_faifo.py` made the change here. The repository is still `ketvietlab/ket-qt`,
and the Két Symbol icons and Két Design System tokens keep their names.

Update (2026-12-04, later): the repository is now `ketvietlab/faifo-qt`, its tokens come
from Faifo Design 0.4.0 (faifo-qt decision 0006), and KetPlus embeds Porto Faifo instead of
KÉT Sans (ADR 0134).

Update (2026-12-04, Porto Faifo Symbols): the kit's icons are Porto Faifo Symbols 1.1.1 under the
SIL OFL 1.1 (faifo-qt decision 0007), the published successor of Két Symbol with the same codes
and drawings. Distributions carry its OFL text instead of the Két Symbol CC BY 4.0 notice, and
the KetPlus Terminal icon is licensed under the SIL OFL 1.1 too.

## Context

The Qt mock (`mockups/qt`, ADR 0033) and the Terminal mock (`mockups/terminal`,
ADR 0034) are built from the Két Qt kit (`ketvietlab/ket-qt`): Két Design
System tokens, Két Symbol icons, and Qt Widgets and Qt Quick components. The
shipped apps still draw their own palette and icons in `core/src/ui/Theme.cpp`
and in each app. Bringing KetPlus Terminal, KétPlus and KétPlus Pro to the
mocks (#136–#139) requires the same kit in the product build, without two
copies of the tokens.

The kit requires Qt 6.8. Core required 6.5; the Pro build already requires 6.11.

## Decision

- **Core builds the kit from source.** `core/cmake/Dependencies.cmake` fetches
  `ket-qt` pinned to a commit and links `FaifoQt::Tokens`, `FaifoQt::Icons` and
  `FaifoQt::Widgets` into `ketplus_ui`, so every app that uses core's UI sees
  them. They are linked statically. The kit's tests, examples and install rules
  are off, so `cmake --install` of an app ships no FaifoQt headers, archives or
  CMake package. Its build directory lives in each build tree, not in the shared
  FetchContent cache.
- **Qt Quick is opt-in.** `FAIFOQT_BUILD_QUICK` is off unless the including
  project sets it first; Pro turns it on when its QML UI lands (#157).
- **Core requires Qt 6.8.** This is the kit's floor and the oldest Qt a Két
  product ships.
- **Tokens and icons come from the kit only.** Colours, spacing, type and icon
  choices move from the hand-written theme to `faifo::Tokens`, `faifo::Profile` and
  Két Symbol one area at a time, each in its own issue (#141–#143 and the
  per-app tasks). A missing token is added to Két Design System and the kit
  first, then used here; product code does not define its own.
- **Fonts stay with the app.** The kit bundles no fonts. Apps keep registering
  the faces they are licensed to embed (Inter in core, KÉT Sans in Pro).

## Consequences

- Linking the kit changes nothing visible on its own; later changes adopt it
  screen by screen.
- Apps that link `ketplus_ui` also load QtSvg and QtPrintSupport, which the kit's
  icons and Widgets need. KetPlus Terminal deploys both frameworks from now on.
- Builds need Qt 6.8 or newer and network access the first time the kit is
  fetched, like the other pinned dependencies.
- Binary distributions carry the FaifoQt (MPL 2.0), Két Design System tokens
  (MIT) and Két Symbol (CC BY 4.0) notices.
- A kit change reaches the product only through a new pin.

## Alternatives considered

- **`find_package(FaifoQt)` from an installed kit.** Depends on what is installed
  on each machine and does not include the QML module yet.
- **Copy the tokens into core.** Two sources that drift apart from Két Design
  System.
- **A Git submodule.** The other pinned dependencies use FetchContent and the
  shared cache; one more submodule adds checkout steps for no gain.
