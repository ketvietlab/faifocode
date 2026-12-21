# Review and worktree flows

The concept flows of the mock (see "Review and worktree flows" in the
[mock's README](../../README.md)). Rendered offscreen on macOS: 1440 × 900 at zoom 1, the
`narrow` ones at 1024 × 640 with zoom 1.25, and the `pull-requests-team` one at 1440 × 1200.

| Flow | Main state | Error or other states |
|---|---|---|
| Diff review to an agent | [drafts](review-drafts-light.png), [sent](review-sent-light.png) | [the diff changed](review-changed-dark.png), [the send failed](review-failed-narrow-dark.png) |
| Attention | [all repositories](attention-light.png) | [a machine offline](attention-offline-narrow-dark.png), [empty](attention-empty-dark.png) |
| Pull requests in Attention | [a question and a new entry](pull-requests-dark.png), [a team at work](pull-requests-team-light.png) | [two tasks, the user chooses](pull-requests-choose-light.png), [narrow](pull-requests-narrow-dark.png) |
| Worktree setup | [settings](setup-settings-narrow-light.png) | [changed since approval](setup-changed-light.png), [a command failed](setup-failed-dark.png) |
| Worktrees | [selection](worktrees-light.png) | [a machine offline](worktrees-offline-narrow-dark.png), [mixed results](cleanup-results-dark.png) |
| Turn history | [preview](rewind-preview-light.png), [done](rewind-done-dark.png) | [failed](rewind-failed-narrow-light.png) |

```sh
FaifoCodeMock --screen=workspace --state=review-drafts --light --screenshot=review-drafts-light.png
FaifoCodeMock --screen=workspace --state=rewind-failed --light --size=1024x640 --zoom=1.25 --screenshot=rewind-failed-narrow-light.png
```

In the narrow workspace the conversation header and the composer's model line are already
tight beside an open content pane; these flows did not change them.
