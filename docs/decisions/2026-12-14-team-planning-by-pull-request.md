# Team Planning is the leader's pull request

The shared Markdown plan kept planning apart from the repository: the plan could
not carry decision records, mocks or images, and nothing marked the moment it was
agreed. Owners asked for one simple loop instead: plan with the leader alone, let
the leader commit the plan and open a pull request, and split tasks once the
owner merges it.

Planning is now a pull request from the leader. The owner opens planning on the
Team board (**New planning**). The leader works on the branch
`team/<team-id>/plan-<n>` in a checkout of its own, made from the integration
tip, and writes whatever the plan needs: documents, ADRs, mocks. No product code.
When the owner agrees, the leader commits, pushes and opens a pull request into
the integration branch. The engine finds that pull request by its branch, as it
does for tasks, and watches it. When it merges into the integration branch,
planning ends, the leader's turn runs in its copy of the integration branch
again, and the leader is told to split the merged plan into tasks that cite the
pull request.

While planning is open, work already started continues; only tasks not yet
started wait, and the leader creates no task. A pull request closed without
merging, or one that is not from the plan branch into the integration branch,
leaves planning open. The owner can still end planning by hand. Each planning
gets the next number and its own branch.

The shared Markdown plan becomes read-only. An existing team keeps it for
reading, and no team starts a new one: a client that asks for the document mode
at creation gets planning by pull request. The managed Planning rounds of older
clients are unchanged.

See [Team Planning engine](../team-planning-engine.md) for the protocol.
