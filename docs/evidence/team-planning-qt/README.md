# Desktop Team Planning verification

Product and test sources: `4edc63cb0573c826c22ecacd18e829f2fe9821e0`.
The evidence commit adds only documentation and synthetic fixture captures.
The macmini ran arm64 macOS 27.2.1, Qt 6.12.0, and the Debug Pro preset.
The captures render the production Qt Widgets Team Page against a fake local
daemon with the offscreen platform plugin. They do not show a live GitHub
mutation or a running provider.

| Capture | State | Team Page bounds | Appearance |
| --- | --- | --- | --- |
| [Three columns](planning-0-100-3.png) | Waiting for owner, long plan path | 1050 × 940 pt | Follow System, 100% |
| [Two columns](planning-1-125-2.png) | Waiting for owner, long plan path | 800 × 1175 pt | Light, 125% |
| [One column](planning-2-125-1.png) | Waiting for owner, long plan path | 475 × 1175 pt | Dark, 125% |
| [Target changed](planning-target-changed.png) | Host reports a different base on an open PR | 1024 × 800 pt | Test application default, 100% |

The checked-in images crop the panel. Compare against the [approved mock
references](../../../mockups/qt/evidence/team-planning/README.md) by panel
content width, since the mock viewport includes the application sidebar.
The label stays above the value and the long path spans two columns when
available. The native panel shows real-state labels rather than the mock's
simulation controls. The facts fit within the grid, and actions wrap in a
separate row. The target-change prompt lists the PR, pinned target and
reported target, with separate recovery actions.

The suite generated 37 captures with `FAIFOCODE_PLANNING_GRABS` set. It
asserted the three column counts, containment and full wrapped-text height
in Light, Dark and Follow System at 90%, 100%, 110% and 125%. The target-change
fixture exercised keyboard focus, retry refusal, and omission of retry when
the host reports a merge into the wrong branch. The normal leader-authorized
flow showed neither a manual owner step nor the recovery controls. Daemon
fixtures verified the accepted-head precondition and checked actual host
facts before completion. These are not an atomic lock on the target branch.

## Build and tests

Full `cmake --build --preset dev --parallel 6` completed (exit 0).
Unfiltered `ctest --preset dev --parallel 3 --output-on-failure` ran 325
targets: 322 passed, two failed and the SSH install transaction target
skipped. Team Dialogs, Goal Form, Team Page, Team Page Refresh, Team Page Language,
Agent Workspace View and the Team Planning daemon matrix passed. Lite was not
run because no `core/` files changed.

The two failures also reproduced on unchanged base `e0865830a` on this
macmini: `faifocode_remote_job_steps_tests` reported a completion payload
shape difference and `faifocode_agent_background_tools_tests` expected
instruction wording that is absent. The final full run and an isolated retry
both passed the desktop session discovery, Team Task and Team Remote targets
that had failed intermittently on earlier runs. An earlier Qt geometry check
caught a clipped label at narrow width; `4edc63cb0` removed the incompatible
vertical size policy and passed the complete geometry matrix.

The changes do not add or remove legacy theme selectors or palette fields.
There was no bundle install, deployment, provider-quota test, or live PR merge.
