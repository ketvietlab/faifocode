# Team Planning native review evidence

Captured from the standalone Qt mock on arm64 macOS with the Cocoa platform
plugin and synthetic data. Viewport sizes are window sizes in points.

| Capture | State | Viewport | Appearance | What to inspect |
| --- | --- | --- | --- | --- |
| [Approved](approved-light.png) | `planning-approved` | 1440 × 900 | Light, 1× | Exact revision approved, merge offered, no implementation tasks yet |
| [Impact overview](impact-dark.png) | `planning-impact` | 1024 × 640 | Dark, 1.25× | Reopened round and current work protection |
| [Impact controls](impact-actions-dark.png) | `planning-impact`, `--scroll=0.16` | 1024 × 640 | Dark, 1.25× | Owner options, confirm scope held, prior plan accessible, controls fit on wrapped rows |
| [Long name and path](reference-light.png) | `planning-missing-reference` | 1024 × 640 | Light, 1.25× | Title wraps without overlapping team actions and the relative path wraps inside the panel |

Use `--screen=teams --state=<state> --size=<width>x<height> --light|--dark
--zoom=<zoom> --screenshot=<file>` to reproduce. The board scrolls at the
narrow size, so the impact pair shows the top and the action rows separately.
The missing Atlas action is below the fold in the long-title capture.

The Cocoa `--state=planning-live --size=1024x640 --check-state` check changes
theme, enters Follow System and changes zoom without losing the in-memory
round. It then opens the Markdown editor and leader conversation, publishes a
task after a simulated merge, reopens Planning and runs both New team paths.
This is neither a backend check nor a product build.
