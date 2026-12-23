# Secure Keyboard Entry in FaifoTerm (#615)

Captures of `mockups/terminal` with a sample shell, at 2x:

- `secure-light.png`, `secure-dark.png`: the labelled lock in the tab strip while it is on;
- `zoomed-light.png`, `zoomed-dark.png`: the lock beside **Show all 3 panes**, while one pane of
  a split tab is zoomed;
- `menu-light.png`, `menu-dark.png`: the application menu. The kit draws it into the capture;
  in the app macOS draws it in the menu bar.

```sh
FaifoTermMock --demo --light --secure --screenshot=secure-light.png
FaifoTermMock --demo --light --secure --panes=3 --zoomed --screenshot=zoomed-light.png
FaifoTermMock --demo --light --secure --app-menu --screenshot=menu-light.png
```
