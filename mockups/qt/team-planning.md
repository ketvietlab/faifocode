# Team Planning prototype

The team board shows Planning as a phase, not as a task or a stalled turn. The
repository Markdown file is the only plan body. The board carries its relative
path, revision and review metadata, not a second editable plan. Decisions and
Atlas are optional references, not approval records.

| Surface | Existing behavior | Planning flow |
| --- | --- | --- |
| New team (TeamsScreen) | Creates local member conversations and an empty team board | Off preserves that path. On opens an empty Planning round with a leader and no implementation tasks or assignments. |
| Team board and team fixture | Tracks members, decisions and task rows | Shows the round, branch, reviewer, PR, and the next action. A round is not a task row. |
| Leader conversation (Workspace) | Opens a member by conversation number | Discuss scope with the leader. Return to the team to inspect the artifact and gates. |
| Files & Editor | Previews Markdown and shows its source | Opens the round's repository-relative plan, including a prior merged round. |
| Review and merge | Existing board review concerns task PRs | Planning has its own simulated PR. Owner scope and reviewer verdict are separate and apply to the same revision. Merge failure can be retried. |
| Active Team | Shows task progress | Owner can reopen Planning. A new round gets a separate branch and PR. Running work retains allowed scope, unstarted work waits, and changes to running work need a separate owner decision. |

The leader drafts and revises, then may publish task changes after a simulated
merge into integration. The owner locks scope and decides whether changes may
affect running work. The reviewer independently checks the current revision.
Ending Planning never starts tasks, and new tasks wait for the owner.

All identities, artifacts, conversations and transitions are local fixtures.
The prototype does not change checkout locks, create Git branches or pull
requests, run providers, schedule work, or implement daemon authorization.
