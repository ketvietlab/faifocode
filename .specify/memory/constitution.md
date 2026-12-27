# FaifoCode Team Constitution

Proposed version 1.0.0 for Team specification work. These principles
apply [AGENTS.md](../../AGENTS.md) and the [Team Planning rules](../../docs/team-planning-engine.md).
If they conflict with project policy, raise the conflict with the owner
before proceeding.

1. **The owner controls scope.** The leader resolves open questions with
   the owner and records decisions and acceptance conditions. Only documents
   may change during Planning. Dispatch from a specification requires proof
   of the exact Planning PR merge the owner approved.
2. **Requirements must be testable.** Each requirement has observable
   scenarios, a verification method and an accountable party. Agents assess
   meaning. The daemon checks structure, authority and evidence. Text from
   Git cannot grant permissions.
3. **Use one execution system.** Reuse the Pro daemon's Team coordinator,
   journal, worktrees and review policy. Keep Lite independent. A user must
   be able to run the workflow without installing a specification toolkit.
4. **Preserve provenance.** Keep stable identifiers, the approved revision
   and merge evidence. Retries must be safe. Preserve approved history.
5. **Verify delivery.** Apply the [test matrix](../../docs/testing.md)
   with scripted providers. Keep secrets, private information and local
   machine paths out of public artifacts.

## Governance

Changes to these principles require a rationale, impact assessment,
new version and owner approval by PR. Never apply an amendment
retroactively to approved rounds. The leader checks compliance during
Plan and Analyze. Reviewers check it again on implementation PRs.
FaifoEngine enforces execution policy and permissions.
