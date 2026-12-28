# Recover manually ended Spec-driven Planning from a verified merge

Manual end remains a distinct journal event. An owner can recover approval if
the daemon can bind the selected round to an actual merged GitHub PR and match
its repository, base, checked head, feature and file identities. The host's
observed source branch can differ from the generated Planning branch. History
shows that difference before the owner confirms it. A cancellation has no
recovery path.

Preview does not write the journal. The local owner's confirmation carries the
preview ID and a complete list of deliverable choices. The daemon re-observes
the host and checks the team revision and preview again. It writes approval,
existing task links and a retry receipt in one journal transaction. A recovered
round uses the same approved record as a normal merge. The separate
`planning_recovered` event preserves the timeline without rerunning the original
Planning-end side effects.

Task reconciliation uses the deliverables from the verified merge, checks the
task's repository, integration branch, lane, steps, criteria and dependencies,
and keeps task IDs and states. Existing links from other rounds cannot be
claimed. A group with no matching task can be left for the existing handoff.
Recovery neither creates a task nor grants review or merge credit to an
existing task.

For an older current-round record without a saved manual-end base, the engine
requires the original repository to still be the current repository and
verifies against its current integration branch. An older historical record
without a saved base requires a new check and approval. The recorded evidence
does not authorize writes in a different repository.
