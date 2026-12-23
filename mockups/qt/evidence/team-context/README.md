# Context limits: New team and a team's settings

A proposal for review; the app has no control for these limits yet. Captured from the Qt mock,
offscreen, with synthetic content. Files ending in `-light` and `-dark` are 1440 × 900 at zoom 1.

New team, `--screen=teams --open=<state>`, scrolled to the members:

| Files | State | Shows |
|---|---|---|
| `new-team-*` | `new-team-context` | Each role's limit right of its model and effort, at the default |
| `new-team-custom-*` | `new-team-context-custom` | A typed limit and its range |
| `new-team-invalid-*` | `new-team-context-invalid` | A refused number; Create stops at it |
| `new-team-off-*` | `new-team-context-off` | Every limit off, and what still applies |
| `new-team-no-reviewer-*` | `new-team-context-no-reviewer` | No reviewer: its model and limit are disabled |

A running team, Team actions › Context…:

| Files | State | Shows |
|---|---|---|
| `menu-*` | `team-actions` | The menu item and its summary |
| `settings-*` | `team-context` | The defaults; Save and Restore defaults are off |
| `settings-custom-*` | `team-context-custom` | A typed limit, ready to save |
| `settings-invalid-*` | `team-context-invalid` | Two refused numbers; Save is off |
| `settings-off-*` | `team-context-off` | Every limit off |
| `settings-saving-*` | `team-context-saving` | A save in progress; Close leaves it running |
| `settings-error-*` | `team-context-error` | A failed save that keeps the draft |
| `settings-no-reviewer-*` | `team-context-no-reviewer` | A team whose leader reviews |

Narrow, 1024 × 640 at zoom 1.25: `new-team-narrow` (light), `new-team-invalid-narrow` (dark),
`settings-narrow` (light), `settings-invalid-narrow` (dark), `settings-error-narrow` (light).
`new-team-zoom150` is `new-team-context-custom` at 1024 × 1100 and zoom 1.5, where the limit goes
under the model. `new-team-vi` and `settings-vi` add `--state=vi`, a team that works in Vietnamese.

```sh
FaifoCodeMock --screen=teams --open=team-context-error --dark \
  --size=1440x900 --zoom=1 --screenshot=settings-error-dark.png
```
