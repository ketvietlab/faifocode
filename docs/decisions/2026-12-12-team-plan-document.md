# Team Planning is a shared Markdown document

Superseded by [Team Planning is the leader's pull request](2026-12-14-team-planning-by-pull-request.md):
the document is read-only.

Planning gives the owner and the leader a common view of upcoming work. A plan
can change while other tasks are already underway. The previous round, owner
approval, and plan PR introduced a separate path for decisions that the team
could express in its ordinary tasks.

Store one small Markdown document per team in the private team journal. Show it
on the Team board, with local Markdown export. Give the leader read and edit
tools so it can turn the plan into ordinary tasks and assign them under the
existing task permissions. Use a plan revision to prevent simultaneous edits
from silently overwriting one another.

Opening, editing, and saving the plan has no effect on scheduling. Task
permissions, dependencies, review, and merge continue to come from the task
workflow. When the engine loads an existing team, it withdraws open first-plan
prompts and restores assignments held by Planning. It keeps the legacy
artifacts and can read the latest committed Markdown into the new editor.
Older clients can still create teams under the previous wire contract.

See [Team Planning engine](../team-planning-engine.md) for the protocol and
upgrade behavior.
