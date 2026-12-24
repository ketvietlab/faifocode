# Terminal, SSH machine, background task and Agent Team audit

Audit date: 2026-12-24. Task: T-25. Audited integration commit:
`5a9a3ef80d367c02ce3654e155a594930314bbb6`.

The [daemon/agent](daemon-agent.md) and [public-surfaces](public-surfaces.md)
reports cover a November baseline. This audit covers four areas that were added
after it. This document records scope, method, trust assumptions and limits only.
It states no results, good or bad, and is not a release approval. Audit evidence
stays outside the public tree ([testing](../testing.md)). To report a suspected
vulnerability, follow [`SECURITY.md`](../../SECURITY.md).

## Scope

| Area | What was examined | Main sources |
| --- | --- | --- |
| Terminal | Data printed by programs: links, clipboard, control sequences and titles; paste; saved sessions; terminal text attached to a prompt | `core/src/terminal`, `modules/ai/src/agent` |
| Linux machine over SSH | Host keys and daemon identity, port/agent/X11 forwarding, daemon installation, paths and commands sent over SSH, socket and token permissions, remote shells | `modules/remote/src/ssh`, `modules/remote/src/terminal`, `apps/daemon/src/terminal` |
| Background tasks | Permission of a task compared with the turn that started it, approval, ownership of output and stop requests, worktree setup commands | `apps/daemon/src/runtime`, `apps/daemon/src/setup` |
| Agent Team | Messages between agents and untrusted content, user and leader identity, roles, folder removal, review evidence and merge completion, separation between tasks and repositories, commands from a paired device | `apps/daemon/src/agents`, `apps/daemon/src/teams` |

## Method

- Source review from each entry point to the action it causes, compared with the
  architecture documents and decision records for the area.
- Small offline programs that ran selected product functions, or copies of their
  logic, with harmless input in a private temporary folder.
- Reports separate what was run from what was inferred from source.

No product code changed. No provider request, real remote machine, hosted service
or user data was used.

## Trust assumptions

- The operating system account is the boundary on one computer. A program that
  already runs as that account and can read the owner token acts as the owner
  ([ADR 0027](../decisions/0027-conversation-numbers-and-agent-messaging.md)).
- Text from terminal programs, repository files, diffs, pull requests, web pages
  and other agents is untrusted data. It grants no permission.
- Sender identity, team role and task ownership come from the daemon, never from
  message text.
- The system OpenSSH client, Git, the GitHub CLI and Qt behave as documented.
- The user decides whether to trust an SSH host key and a changed daemon identity.

## Limits

- The desktop app, a running daemon, a real SSH connection, a real installation
  and a live pull request were not exercised as part of this audit.
- The effect of untrusted text on a model was not measured.
- The Windows terminal backend, the build-node runner, the hosted services and
  the mobile apps were outside the review.
- The review describes one commit. Later changes need their own review.
