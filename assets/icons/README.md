# Application icon and brand sources

The FaifoCode logo is one drawn word: `core/assets/brand/faifocode-logo-light.svg` for light
grounds and `faifocode-logo-dark.svg` for dark ones. Its letters come from the FaifoApp logo,
whose bridge is the bar of the e, so there is no mark beside it. "Faifo" is `#020C57` (white on
dark), "Code" `#003BEC` (`#3563FF`) and the bridge `#3F8BFC` (`#01C6FC`). The desktop app, its
tests, the README and the mock in `mockups/qt` all load these two files. It is drawn in a box
1.45× as high as the type size it stands beside, by the widget `core/src/ui/BrandLockup.*`,
`modules/ai/src/agent/qml/BrandLockup.qml` and `mockups/qt/qml/parts/BrandLockup.qml`.

FaifoText keeps its lockup: its mark at 1.45× the wordmark pixel size, a gap of 0.12× the mark
and `FaifoText` in Porto Faifo Sans Bold 700 (SIL OFL 1.1).

The application icon is a drawing too: two angle brackets that lean like the F of the logo, with
the bridge of its e between them. It stands beside no logo. The logo and the icon are not licensed
under MPL 2.0; all rights reserved. Each file is a full square with its ground; the platform or
`render-brand.swift` gives it its corners.

| Drawing in `assets/brand/` | Used for |
| --- | --- |
| `faifocode-icon.svg` | Every icon of 64 px and more |
| `faifocode-icon-small.svg` | Less than 64 px: a wider gap and a thicker bridge |
| `faifocode-icon-dark.svg`, `faifocode-icon-tinted.svg` | The dark and tinted icons of the iPhone app, which keeps copies |

The ground runs from `#0A47FF` to `#020C57` (dark: `#101A5C` to `#01051F`), the brackets are white
and the bridge is `#01C6FC`. The desktop icon has it on a tile inside the macOS icon grid (824 px on
1024 px) and carries no "Pro". FaifoText has its own icon, its mark on a white tile.

Run `assets/icons/generate-app-icons.sh` on macOS (swiftc with AppKit/CoreText,
`sips`, `iconutil`, Python 3). It downloads the pinned Porto Faifo Sans release (or uses
`WORDMARK_FONT=/path/PortoFaifoSans-Bold.ttf`) and writes:

| Output | FaifoText (`core/`) | FaifoCode |
| --- | --- | --- |
| macOS icon, 16–512 @1x/@2x | `core/assets/icons/FaifoCode.icns` | `assets/icons/FaifoCode.icns` |
| Windows icon, 16–256 | `core/assets/icons/FaifoCode.ico` | `assets/icons/FaifoCode.ico` |
| Window icon, 1024 px | `core/assets/brand/faifocode-app-icon.png` | `assets/brand/faifocode-app-icon.png` |
| Linux hicolor, 16–512 | `core/assets/linux/hicolor` (`faifocode`) | `packaging/linux/hicolor` (`faifocode-pro`) |
| Icon in the Markdown samples, 256 px | `core/assets/brand/faifocode-mark-256.png` | `assets/brand/faifocode-mark-256.png` |
| FaifoText lockup mark, 256 px | `core/assets/brand/faifotext-mark-256.png` | |
| FaifoText README lockup, light/dark | `core/assets/brand/faifocode-lockup-*.png` | |
| DMG logo | | `packaging/macos/dmg-lockup.png` |
| MSIX logos, 44/50/150 px | | `packaging/windows/msix/Assets` |

The Linux desktop entries are `core/assets/linux/faifocode.desktop` and
`packaging/linux/faifocode-pro.desktop`; each edition installs its entry and icons
into `share/applications` and `share/icons/hicolor`. `core/` keeps its own copies
because it builds without the Pro directories.

FaifoTerm keeps its own icon (`core/assets/brand/faifoterm.svg`,
SIL OFL 1.1, see `third_party/licenses/Porto-Faifo-OFL-1.1.txt`), exported by
`core/assets/icons/generate-terminal-icon.sh`.

Bundle identifiers, executable names, file names and settings locations keep the
faifocode names; renaming them needs a migration.
