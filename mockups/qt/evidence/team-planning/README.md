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
round. It checks that an existing editor tab reads a newly saved revision,
the leader conversation follows the current round's simulated branch, and
a focused stage action leaves focus on the panel heading. It also publishes a
task after simulated merge, reopens Planning, runs both New team paths and
checks that two Planning teams in one repository cannot share a plan path,
branch, PR number or Markdown source.
This is neither a backend check nor a product build.
