# 0134: Ship Porto Faifo as the interface and code font

Status: accepted
Date: 2026-12-04

## Context

The kit takes its tokens from Faifo Design 0.4.0 (faifo-qt decision 0006). Its
`font-sans` names Porto Faifo Sans and its `font-mono` Porto Faifo Mono, and KÉT Sans is
no longer in either stack. FaifoCode embedded KÉT Sans 1.1 for the interface and KÉT Sans
Mono 0.10.4 Medium for code. With the new tokens, QML kit text would fall back to Inter or
the platform font while the widget chrome stayed in KÉT Sans.

Porto Faifo (`ketvietlab/porto-faifo`) publishes Sans and Mono releases under SIL OFL 1.1
with full Vietnamese coverage and no Reserved Font Name.

## Decision

- Every edition embeds Porto Faifo Sans 1.1.1 (Light, Regular, Medium, SemiBold, Bold) and
  Porto Faifo Mono 1.1.1 (Regular, Medium) from the official release archives, pinned by
  SHA-256 in `core/cmake/BundledFonts.cmake`. KÉT Sans and KÉT Sans Mono are no longer
  shipped, and `core/assets/fonts` is removed.
  Update (2026-12-23): Sans and Mono are pinned at 1.1.2, with the same faces and the same
  licence text. Porto Faifo Symbols (in FaifoQt) and the approved lockups stay on 1.1.1.
  Update (2026-12-25): Sans and Mono are pinned at 1.3.0, and Mono gains Bold. Its advance
  is that of Regular and Medium, so bold text stays on the column grid.
- Porto Faifo Sans is the interface face for widgets, QML and the drawn wordmark
  (`BrandLockup`). Porto Faifo Mono is the default editor, diff and terminal face, drawn at
  its Regular weight. The kit's FaifoCode profile names it first (faifo-qt).
- A saved editor family of KÉT Sans Mono, under either spelling, becomes Porto Faifo Mono.
  A saved terminal family of KÉT Sans Mono reads as unset, so the profile's monospace is used.
- The approved raster lockups, app icons and DMG background keep their KÉT Sans artwork
  until they are redrawn; `assets/icons/generate-app-icons.sh` still fetches KÉT Sans for
  that. Update: the FaifoCode rename redrew the README and DMG lockups in Porto Faifo Sans
  Bold, and the script now fetches Porto Faifo Sans; the app icons carry no text.

## Code weight

Added 2026-12-25. Porto Faifo Mono had no Bold until 1.3.0, so a request for 700 made Qt embolden the
Medium face. Measured at 14 px: 71% more ink than Regular on Windows (29% on macOS), and on
Windows a 9 px advance against 7.98 px, which broke the column grid on lines with keywords.

- The default light and dark themes draw code at Regular on every platform; keywords, types
  and the matching brackets differ by colour (and the brackets by background) alone. The
  project owner chose this over Medium keywords. Only Markdown's own emphasis (strong text
  and headings) asks for a heavier face. This holds even if the family gains a Bold.
- Bold asked for by a theme or by Markdown is drawn with the family's real face of weight 600
  or more (the closest to 700), else with Medium (`core/src/ui/EmphasisWeight.cpp`). The
  editor, the diff view and code blocks in documents follow it, so nothing synthesises a face.
- Scintilla's Qt layer turns every weight above 500 into Bold and the rest into Normal, which
  drew Medium as Regular. The build patches that one line in its copy of `PlatQt.cpp`
  (`core/cmake/Dependencies.cmake`) to pass the weight through.

The terminal asks for Bold whatever the family has. With Porto Faifo Mono that is the real
Bold. Medium was tried first: on Windows it has 8% more ink than Regular, too little to tell
a bold directory name or error from the text beside it. For the same reason a family that
stops at Medium or has one face is still emboldened by Qt in the terminal. Linux is the
exception: Qt's FreeType engine never emboldens a fixed-width face, so there such a family shows
bold in its heaviest face, and a family with Regular alone does not show it.

Comment italics are still synthesised: the release carries no Italic face.

## Consequences

The interface and code type change in every edition, and an existing KÉT Sans Mono user
sees Porto Faifo Mono after the update. Release notices ship `Porto-Faifo-OFL-1.1.txt`
instead of the two KÉT licences.

## Alternatives considered

- Keep KÉT Sans and put it back in front of the kit's stacks through the FaifoCode profile.
  The kit would then differ from Faifo Design in FaifoCode alone, and the FaifoCode wordmark
  would stay in the previous brand's face.
- Ship both families. It doubles the font resources and leaves two faces competing for the
  same roles.
