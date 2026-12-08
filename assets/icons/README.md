# Application icon and brand sources

The mark (`assets/brand/faifocode-mark.png`, 1024 px) is the approved artwork
from `mockups/qt/assets/faifocode-mark-v2.png`, in the interface's accent blue. It is
not licensed under MPL 2.0; all rights reserved. The wordmark is `FaifoCode` in
Porto Faifo Sans Bold 700 (SIL OFL 1.1), with "Code" and the framed Pro badge in the
accent-text blue (`#1238DB` light, `#9EB5FF` dark). The product was named FaifoCode until
the display rename; the mark did not change.

Lockup geometry, shared by `mockups/qt/qml/parts/BrandLockup.qml`,
`modules/ai/src/agent/qml/BrandLockup.qml`, the widget `core/src/ui/BrandLockup.*`
and `render-brand.swift`: the mark is 1.45× the wordmark pixel size, the gap is
0.12× the mark; the Pro badge starts 0.3× the wordmark size after it, with 0.6× text,
centred on the x-height, with a 1.5 px stroke at 17 px.

Both editions use the same app icon: the mark on the white tile of the mock's
Brand screen, inside the macOS icon grid (824 px tile on 1024 px). The icon has no
"Pro"; the edition shows in the lockup only.

Run `assets/icons/generate-app-icons.sh` on macOS (swiftc with AppKit/CoreText,
`sips`, `iconutil`, Python 3). It downloads the pinned Porto Faifo Sans release (or uses
`WORDMARK_FONT=/path/PortoFaifoSans-Bold.ttf`) and writes:

| Output | Lite (`core/`) | Pro |
| --- | --- | --- |
| macOS icon, 16–512 @1x/@2x | `core/assets/icons/FaifoCode.icns` | `assets/icons/FaifoCode.icns` |
| Windows icon, 16–256 | `core/assets/icons/FaifoCode.ico` | `assets/icons/FaifoCode.ico` |
| Window icon, 1024 px | `core/assets/brand/faifocode-app-icon.png` | `assets/brand/faifocode-app-icon.png` |
| Linux hicolor, 16–512 | `core/assets/linux/hicolor` (`faifocode`) | `packaging/linux/hicolor` (`faifocode-pro`) |
| Widget lockup mark, 256 px | `core/assets/brand/faifocode-mark-256.png` | `assets/brand/faifocode-mark-256.png` |
| README lockup, light/dark | `core/assets/brand/faifocode-lockup-*.png` | `assets/brand/faifocode-pro-lockup-*.png` |
| DMG lockup | | `packaging/macos/dmg-lockup.png` |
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
