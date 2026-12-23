# Approved brand evidence

Rendered with the standalone Qt mock, offscreen, at zoom 1: the brand page at 1600 × 1300, the
other screens at 1600 × 1000. The pictures show the macOS window: its three buttons are drawn, and
the menus are left out, because they belong to the system's menu bar.

- The brand page, with light and dark specimens in both: [light shell](light.png),
  [dark shell](dark.png). Open `--screen=brand` to inspect it interactively.
- The team page with the sidebar tree: [light](teams-light.png), [dark](teams-dark.png)
- The default workspace screen: [light](workspace-light.png), [dark](workspace-dark.png)

The logo is one drawn word, with the bridge of the FaifoApp logo in its e and no mark beside it.
Its box is as high as the box of the earlier lockup, 1.45× the size of the type beside it, so the
layouts keep their sizes. Jay chose this drawing in December 2026.

The mark is the application icon only. Jay approved it, and the `FaifoCode` casing, on 2026-11-12
(D-5). The iOS tiles are 60 pt squircle previews corresponding to a 1024 px design canvas; they are
approval specimens, not release app-icon assets.

Source processing of the mark: alpha values below 8/255 outside the artwork were ignored for crop
bounds, avoiding isolated near-invisible noise in the supplied PNG. Artwork bounds:
(207, 239)–(1049, 998), then a square canvas with a 4% margin per side measured against the final
canvas, resampled to 1024/128/64. The supplied original was not changed. Explicit `-64` and `-128`
names prevent automatic Qt @2x substitution of the 1024 px source.
