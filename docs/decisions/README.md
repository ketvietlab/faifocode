# Architecture decision records

Use ADRs for durable decisions that affect more than one executable, module, or
repository. Examples include protocol formats, trust boundaries, source/license
ownership, compatibility policy, and deployment topology.

Create `NNNN-short-title.md` from this structure:

```text
# NNNN: Decision title

Status: proposed | accepted | superseded
Date: YYYY-MM-DD

## Context
## Decision
## Consequences
## Alternatives considered
```

Do not use an ADR for routine implementation detail. When superseding a
decision, retain the old record and link both documents.

- [0120: GitHub Copilot through a shared ACP adapter](0120-github-copilot-acp-provider.md)
- [0121: Canonical FaifoCode color scheme format](0121-canonical-color-scheme-format.md)
- [0122: Prepare a session before staging a conversation’s first attachment](0122-first-turn-remote-attachments.md)
- [0123: A team's repository can change, and a task can work in its own](0123-team-and-task-repository.md)
- [0124: Consented user-space daemon installation over SSH](0124-consented-ssh-daemon-installation.md)
- [0125: A team works in its leader's language](0125-team-language.md)
- [0126: The daemon owns scheduled agent runs](0126-scheduled-agent-runs.md)
- [0127: The daemon owns background tasks and their completion delivery](0127-daemon-background-tasks.md)
  - [Linux daemon-user environment and containment evidence](0127-linux-containment-evidence.md) (primitive probes, not production acceptance)
- [0128: Authorize each Atlas renderer launch](0128-atlas-renderer-per-launch-consent.md)
- [0131: Paged live session catalog](0131-paged-live-session-catalog.md)
- [0135: Use local clangd for C/C++ definition navigation](0135-local-clangd-definition-navigation.md)
- [0136: Highlight with tree-sitter, keep Lexilla as the fallback](0136-tree-sitter-highlighting.md) (proposed)
- [0137: Editor hover from tree-sitter locals](0137-editor-hover-tree-sitter-locals.md)
- [0138: Cross-file hover from a content-keyed declaration store](0138-cross-file-hover-declaration-store.md)
- [0139: Compact a resting conversation before its prompt cache expires](0139-idle-compaction.md)
- [0140: A team task's worktree lives until its work is merged](0140-team-worktree-lives-until-merge.md)
- [0141: Rename the product to FaifoCode](0141-faifocode-rename.md)
- [0142: A team member resumes its context when it returns to a task](0142-team-member-resumes-task-context.md)
- [0143: A managed agent can fork its owner, continue an earlier child, and work in its own worktree](0143-managed-agent-fork-and-continue.md) (proposed)
- [0144: A Linux machine reached over SSH opens in its own window with the full workbench](0144-machine-windows.md)
- [0145: Give agents access to project memory within a context budget](0145-agent-memory.md) (proposed)

- [English UI and prompt-driven team content](2026-11-18-english-ui-team-content.md)
- [The leader keeps its context, team messages arrive in batches, the leader can interrupt](2026-11-25-team-batched-delivery-and-leader-interrupt.md)
- [Max review passes is the owner's limit](2026-11-30-owner-review-pass-limit.md)
- [The leader closes p2 findings once the reviewer had its passes](2026-12-08-leader-closes-p2-findings.md)
- [The user controls a team's tasks from the desktop](2026-12-08-owner-controls-team-tasks.md)
- [Reporting the pull request keeps a task's acceptance; an unverified merge asks the user](2026-12-08-pr-report-keeps-acceptance.md)
- [Max review passes is the number of passes that run by themselves](2026-12-08-max-review-passes-run-automatically.md)
- [A team task has steps; one task is one deliverable](2026-12-09-team-task-steps.md)
- [The leader is woken at once; a reviewer keeps one context per pull request](2026-12-09-leader-woken-at-once-reviewer-context-per-pr.md)
- [The Pro desktop reaches Windows users through the Microsoft Store as an MSIX](2026-12-08-windows-store-msix.md)
- [A team can plan with the user before the leader creates tasks](2026-12-09-team-planning-first.md)
- [Team Planning is a shared Markdown document](2026-12-12-team-plan-document.md)
- [Team Planning is the leader's pull request](2026-12-14-team-planning-by-pull-request.md)
- [A team may have no reviewer; its leader reviews](2026-12-14-leader-reviews-without-reviewer.md)
- [A dev build keeps the provider CLIs and the Claude sidecar current](2026-12-15-dev-build-agent-updates.md)
- [Pairing without a second approval](2026-12-15-pairing-without-a-second-approval.md)
- [A team has up to ten developers and three reviewers](2026-12-16-larger-teams.md)
- [Google Antigravity runs through its own ACP server](2026-12-17-google-antigravity-provider.md)
- [What the host adds to a leader's context](2026-12-21-leader-context-overhead.md)
- [`/compact` runs through FaifoEngine](2026-12-21-manual-compaction.md)
- [A worktree is set up on request](2026-12-22-worktree-setup-on-demand.md)
- [Attention: one list of what waits for the user](2026-12-22-desktop-attention.md)
- [Terminal shell integration: marks from the shell, as untrusted annotations](2026-12-22-terminal-shell-integration.md)
- [Terminal links: found under the pointer, opened by one rule](2026-12-23-terminal-links.md)
- [Watch a terminal session from the phone](2026-12-22-terminal-phone-watch.md)
- [A Linux machine's terminal runs in its daemon](2026-12-22-linux-machine-terminal.md)
- [A Linux machine's Atlas is shown from a private copy on this computer](2026-12-22-linux-machine-atlas.md)
- [Managed process jobs on Windows](2026-12-22-windows-managed-process-jobs.md)
- [FaifoTerm offers Secure Keyboard Entry on macOS](2026-12-22-terminal-secure-keyboard-entry.md)
- [Badges and notifications for commands that finish out of sight](2026-12-23-terminal-command-notices.md)
- [FaifoTerm saves windows in one versioned layout format](2026-12-23-terminal-window-layout-format.md)
- [FaifoTerm is automated with AppleScript only](2026-12-23-terminal-automation.md)
- [The team leader cleans up folders on build machines](2026-12-24-build-machine-folders.md)
- [An approval question has a local and an outgoing copy](2026-12-24-approval-question-copies.md)
- [Worktree names are sealed with one key per machine](2026-12-24-sealed-worktree-names.md)
- [FaifoEngine downloads agent tools after installation](2026-12-25-agent-tool-downloads.md) (not followed)
- [Claude runs from a pair the user installs](2026-12-25-claude-user-installed-pair.md)
- [A Git command counts from when it left the window](2026-12-25-git-sent-clock.md)
- [Grok Build replaces Cursor in the first public release](2026-12-25-grok-build-provider.md)
- [A change to a machine's files counts from when it left the window](2026-12-26-file-change-sent-clock.md)
- [The journal keeps only the newest task list of a conversation](2026-12-27-replaced-task-lists.md)
- [A team's Members line and its folded state marks](2026-12-27-team-members-line.md)
- [Refresh a team: archive finished work, new member contexts](2026-12-28-team-refresh.md)
- [The agent's browser is a tab the user can watch and use](2026-12-28-agent-browser-tab.md) (accepted for step 1; steps 2 to 4 proposed)
- [One window and one sidebar hold every machine](2026-12-30-one-window-for-every-machine.md)
- [A team's leader reads updates that can wait in one turn](2026-12-30-leader-update-hold.md)
- [A conversation hands over to a new context](2026-12-30-session-handover.md)
- [The browser tools can keep a login and fill an unseen secret](2026-12-30-browser-saved-logins.md)
