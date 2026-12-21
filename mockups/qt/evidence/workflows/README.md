# Review and worktree flows

The six concept flows of the mock (see "Review and worktree flows" in the
[mock's README](../../README.md)). Rendered offscreen on macOS: 1440 × 900 at zoom 1, and the
`narrow` ones at 1024 × 640 with zoom 1.25.

| Flow | Main state | Error or other states |
|---|---|---|
| Diff review to an agent | [drafts](review-drafts-light.png), [sent](review-sent-light.png) | [the diff changed](review-changed-dark.png), [the send failed](review-failed-narrow-dark.png) |
| Attention | [all repositories](attention-light.png) | [a machine offline](attention-offline-narrow-dark.png), [empty](attention-empty-dark.png) |
| Pull request watch | [merged](watch-merged-narrow-dark.png) | [turn limit](watch-limit-light.png) |
| Worktree setup | [settings](setup-settings-narrow-light.png) | [changed since approval](setup-changed-light.png), [a command failed](setup-failed-dark.png) |
| Worktrees | [selection](worktrees-light.png) | [a machine offline](worktrees-offline-narrow-dark.png), [mixed results](cleanup-results-dark.png) |
| Turn history | [preview](rewind-preview-light.png), [done](rewind-done-dark.png) | [failed](rewind-failed-narrow-light.png) |

```sh
FaifoCodeMock --screen=workspace --state=review-drafts --light --screenshot=review-drafts-light.png
FaifoCodeMock --screen=workspace --state=rewind-failed --light --size=1024x640 --zoom=1.25 --screenshot=rewind-failed-narrow-light.png
```

In the narrow workspace the conversation header and the composer's model line are already
tight beside an open content pane; these flows did not change them.
