# Secure Keyboard Entry in FaifoTerm (#615)

Captures of `mockups/terminal` with a sample shell, at 2x:

- `secure-light.png`, `secure-dark.png`: the labelled lock in the tab strip while it is on;
- `menu-light.png`, `menu-dark.png`: the application menu. The kit draws it into the capture;
  in the app macOS draws it in the menu bar.

```sh
FaifoTermMock --demo --light --secure --screenshot=secure-light.png
FaifoTermMock --demo --light --secure --app-menu --screenshot=menu-light.png
```
