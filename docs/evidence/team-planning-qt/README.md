# Desktop Team Planning verification

Initial product and test sources: `4edc63cb0573c826c22ecacd18e829f2fe9821e0`.
The target-change image was recaptured for the final review follow-up below.
The test Mac ran arm64 macOS 27.2.1, Qt 6.12.0, and the Debug Pro preset.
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
test Mac: `faifocode_remote_job_steps_tests` reported a completion payload
shape difference and `faifocode_agent_background_tools_tests` expected
instruction wording that is absent. The final full run and an isolated retry
both passed the desktop session discovery, Team Task and Team Remote targets
that had failed intermittently on earlier runs. An earlier Qt geometry check
caught a clipped label at narrow width; `4edc63cb0` removed the incompatible
vertical size policy and passed the complete geometry matrix.

The changes do not add or remove legacy theme selectors or palette fields.
There was no bundle install, deployment, provider-quota test, or live PR merge.

## Review follow-up

Product and test sources: `059ece267`. This round's target-change capture was
922 × 398 pt rather than 922 × 584 pt at the same window size. The PR fact
identifies the last reported target, and the recovery prompt distinguishes it
from the pinned target. The native fixture checks the gaps between the title
and status and between the outcome and recovery controls.

The fake-daemon tests exercise revision 4's target hold persisting through
revision 5's fresh scope lock and review approval. Retry sends revision 5 as
the owner, does not release tasks, and shows the in-progress status after the
daemon accepts it. The hold still hides retry when the host reports an
already-merged PR. The same fixture verifies offline and reconnect behavior.
A separate history fixture changes the active revision before opening its
listed round and checks that the request and read-only source use revision 5.

- Full Pro build passed with `cmake --build --preset dev --parallel 6`.
- All six focused targets passed in offscreen CTest: Team Dialogs, Goal Form,
  Team Page (including the theme, zoom and width matrix), Team Page Refresh,
  Team Page Language and Agent Workspace (`faifocode_agent_tests`).
- Unfiltered `ctest --preset dev --parallel 3 --output-on-failure`: 320 passed,
  four failed and one skipped out of 325. The two established baseline failures
  above remain. Team Protocol passed when rerun alone. Desktop Session Discovery
  failed an isolated run, then passed a paired isolated run on both unchanged
  integration and the PR branch. No Lite suite was run because `core/` was unchanged.

## Interrupted merge verification follow-up

Product and test sources: `e2cd8d4f5`. The current target-change capture is
922 × 417 pt. The lifecycle badge and the target-change prompt are separate,
so a retained host warning cannot mask review status or a new approval.

The Qt fixture disconnects and reconnects a fake daemon that still reports
`merging`. It verifies that **Check merge again** uses the same round and
revision with a fresh request ID, shares the pending-command guard, and is
not offered while offline. Host verification and deduplication remain with
the daemon. A live task change also rebuilds the panel while **Keep waiting**
is selected, preserving both the collapsed recovery controls and button focus.

The same full Pro build and six offscreen targets passed on the test Mac. In the
unfiltered 325-target run, 322 passed, two failed and one skipped. The two
failures were the established baseline cases, `faifocode_remote_job_steps_tests`
and `faifocode_agent_background_tools_tests`. Team Protocol and Desktop Session
Discovery both passed in this run. No Lite suite was required.

## Live merge versus interrupted merge

Product and test sources: `1f684c3a1`. **Check merge again** is shown only
when the daemon reports recovery available. The Qt fixture hides it while
a merge worker is active and when an older daemon omits the flag. The
daemon fixture restores a persisted merge intent, verifies recovery is
available, then checks that the initial `team.changed` event and a snapshot
taken while the fake host is submitting both report it unavailable.

Full Pro build and all nine focused targets passed, including the six
desktop targets above plus Team Task, Team Protocol and Team Leader Checkout.
The unfiltered Pro run again had 322 passes, the same two baseline failures,
and one skip out of 325. The full Planning daemon fixture matrix passed and
the target-change capture was byte-identical to the previous revision.

## Interrupted retry after a changed target

Product and test sources: `fb52a0d20`. The
[reconnected panel](planning-target-interrupted.png) at 922 × 417 pt shows
**Merge verification interrupted** and the last known target mismatch.
The result of the interrupted attempt is unknown. The owner can inspect
the PR, request a fresh target check, or keep waiting. A resumed live
worker restores **Merging and verifying** and hides the recovery actions.

The Qt fixture covers both interrupted variants (with and without a target
warning), the target and controls after reconnect, and the transition back
to live verification. It also verifies that a host-reported wrong-target
merge does not offer retry. Full Pro build passed. The nine focused targets
passed, with Team Protocol passing in isolation after its intermittent
lookup-count failure. The unfiltered run had 321 passes, three failures and
one skip out of 325. Two failures were the established baseline cases.
Team Remote's temporary-directory cleanup failed in the full run and passed
when rerun on its own. Team Protocol also passed in the full run.
