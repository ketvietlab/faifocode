# New team, and a team's context limits

The approved design. The app has it in New team and in Team actions › Context…: a new team starts
with the leader at 150,000 tokens and the developers and reviewers on Native, and a team made before
the limits keeps 150,000 for each role until someone changes it. The developers' turns (12) and rest
(60 minutes, when the context holds at least 50,000 tokens) stay as they are; both also count with
Native.

Captured from the Qt mock, offscreen, with synthetic content. Files ending in `-light` and `-dark`
are 1440 × 900 at zoom 1 unless a height is given.

New team, `--screen=teams --open=<state>`. With the notice about what a team costs and the choice about
minor findings, the default dialog needs 1005 px where it needed 846, and a 900 px window has room for
852. So it scrolls by about 153 px, to the members; everything above them is in view as it opens.
The layout and the text size stay as they were, and the choice keeps the app's whole explanation.
States with a height below are captured in a taller window. All but the repeat show the whole form:

| Files | State | Shows |
|---|---|---|
| `new-team-*` | `new-team` | New team as it opens at 1440 × 900 |
| `new-team-full-*` | `new-team-context` | The defaults, 1160 high: short fields in four columns, developers and reviewers on Native |
| `new-team-custom-*` | `new-team-context-custom` | A typed limit and its range (1160 high) |
| `new-team-invalid-*` | `new-team-context-invalid` | No name, too few automatic turns and a refused limit, each under its own field (1160 high) |
| `new-team-start-invalid-light` | `new-team-start-invalid` | A start that has passed, under Time; no start is promised |
| `new-team-repeat-invalid-light` | `new-team-repeat-invalid` | A refused interval and repeat time, each under its own field (1400 high, scrolls to the members) |
| `new-team-native-*` | `new-team-context-native` | Every role on Native (1160 high) |
| `new-team-no-reviewer-*` | `new-team-context-no-reviewer` | No reviewer: its model and limit are disabled (1160 high) |

A running team, Team actions › Context…, Automatic turns… and Review…:

| Files | State | Shows |
|---|---|---|
| `menu-*` | `team-actions` | The menu item and its summary |
| `settings-*` | `team-context` | The defaults; Save and Restore defaults are off |
| `settings-custom-*` | `team-context-custom` | A typed limit, ready to save |
| `settings-invalid-*` | `team-context-invalid` | Two refused numbers; Save is off |
| `settings-native-*` | `team-context-native` | Every role on Native, the developers' turns and rest off |
| `settings-saving-*` | `team-context-saving` | A save in progress; Close leaves it running |
| `settings-error-*` | `team-context-error` | A failed save that keeps the draft |
| `settings-no-reviewer-*` | `team-context-no-reviewer` | A team whose leader reviews |
| `turns-*` | `turn-budget` | The team's automatic turns |
| `review-*` | `team-review` | The review fields New team also has, with the choice about minor findings |

Narrow, zoom 1.25: `new-team-narrow` (light) and `new-team-invalid-narrow` (dark) are 1024 × 1980, so
the whole two-column form shows; `new-team-small` is the same form at 1024 × 640, scrolled to its
end, and `new-team-small-zoom150` is New team as it opens at 1024 × 640 and zoom 1.5.
`settings-narrow` (light), `settings-invalid-narrow` (dark), `settings-error-narrow` (light) and
`review-narrow` (dark) are 1024 × 640. `new-team-zoom150` is `new-team-context-custom` at 1024 × 2400 and zoom 1.5. In
these the limit goes under the model. `new-team-vi`, `new-team-vi-narrow`, `settings-vi` and `review-vi` add
`--state=vi`, a team that works in Vietnamese. `before-new-team-light` is the form before these columns.

## The app

Files starting with `app-` are the app's own dialogs, from `captureForReview` in
`faifocode_new_team_form_tests` and `faifocode_team_context_settings_tests`, offscreen and with a
fake engine. The rest of the name is the mock capture it goes with; `older-engine` and `reset-*`
have none, as the mock always has an engine that keeps the limits and a team with the default rule.

The app differs from the mock in these:

- No Start or Repeat: the app's New team has no schedule, so its two planning choices share a row.
- Integration branch is typed, not chosen from a list, and its field fills its column.
- The model button centres its text: `faifo::Button` has no other alignment.
- An engine without the limits shows Not available in their place and says so under the table.
- A model name cut by its button opens its tooltip on keyboard focus as well.
- Context… says what the team's `context_reset` rule makes of the developers' limits: `never`
  ignores them (`app-settings-reset-never-light.png`) and `threshold` leaves out a change of task
  (`app-settings-reset-threshold-dark.png`). The mock's teams all have the default rule.

## What the kit lacks

The mock draws these itself, in `qml/parts`; the app needs them from faifo-qt:

- a field cell with its label above and the control at its own width (`TeamField.qml`,
  `TeamFieldGrid.qml`): `FaifoFieldRow` stretches its control over the whole row;
- a select as wide as its widest choice (`TeamFitSelect.qml`);
- an info button whose tooltip also opens on keyboard focus (`TeamInfoButton.qml`):
  `FaifoIconButton` shows its tooltip on hover only;
- a segmented control for a setting (`TeamSegments.qml`): `FaifoSegmentedControl` ends a binding to
  `currentIndex` when it is used, and tells a screen reader it is a list of tabs.

```sh
FaifoCodeMock --screen=teams --open=team-context-error --dark \
  --size=1440x900 --zoom=1 --screenshot=settings-error-dark.png
```
