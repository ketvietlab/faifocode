# Team Planning native review evidence

Captured from the standalone Qt mock at layout revision `e60956393` on
arm64 macOS with the Cocoa platform plugin and synthetic data. Viewport sizes
are window sizes in points.

| Capture | State | Viewport | Appearance | What to inspect |
| --- | --- | --- | --- | --- |
| [Approved, wide](approved-light.png) | `planning-approved` | 1440 × 900 | Light, 1× | Three columns, owner scope and reviewer approval as separate facts, merge offered |
| [Approved, narrow](approved-narrow-dark.png) | `planning-approved` | 1024 × 640 | Dark, 1.25× | Two columns, full-width plan path, actions wrap underneath |
| [Reopened, wide](impact-wide-light.png) | `planning-impact` | 1440 × 900 | Light, 1× | Three columns, prior-round link, protected running and unstarted work |
| [Reopened, narrow](impact-dark.png) | `planning-impact` | 1024 × 640 | Dark, 1.25× | Two columns, impact copy and owner decision controls |
| [Reopened actions](impact-actions-dark.png) | `planning-impact`, `--scroll=0.16` | 1024 × 640 | Dark, 1.25× | Wrapped action rows and prior-plan link remain reachable by scrolling |
| [Long path, wide](reference-wide-dark.png) | `planning-missing-reference` | 1440 × 900 | Dark, 1.25× | The path spans two of three columns and wraps without colliding with revision |
| [Long path, narrow](reference-light.png) | `planning-missing-reference` | 1024 × 640 | Light, 1.25× | The full path spans the two columns and wraps; long title stays clear of team actions |

Pass `--screen=teams --state=<state> --size=<width>x<height>` plus `--light`
or `--dark`, `--zoom=<zoom>` and `--screenshot=<file>` to reproduce. At the
narrow size the board scrolls to the references. The layout falls back to one
column when the panel has less than 420 zoom-scaled points of inner width.
The Planning state checks verify the expected two- and three-column geometry
at the captured widths, including fact containment and no overlap.

The Cocoa `--state=planning-live --size=1024x640 --check-state` check changes
theme, enters Follow System and changes zoom without losing the in-memory
round. It checks that an existing editor tab reads a newly saved revision,
the leader conversation follows the current round's simulated branch, and
a focused stage action leaves focus on the panel heading. It also publishes a
task after simulated merge, reopens Planning, runs both New team paths and
checks that two Planning teams in one repository cannot share a plan path,
branch, PR number or Markdown source.
This is neither a backend check nor a product build.
