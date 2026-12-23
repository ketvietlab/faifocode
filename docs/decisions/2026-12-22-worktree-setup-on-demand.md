# A worktree's setup is approved once for each repository

Status: accepted
Date: 2026-12-22

## Context

A conversation owns its worktrees ([ADR 0111](0111-worktrees-belong-to-conversations.md)). Reading,
editing and reviewing need nothing but the files, while a build may need packages and generated
code. A repository can describe those commands. Somebody has to decide that they may run, and
when they do.

The first version of this decision ran nothing by itself and asked a person to approve every
worktree. Each approval was a digest of the commands and of every file in the worktree, and the
daemon read the shell commands to find the files and folders they would touch. The product owner
replaced it before it was merged, for two reasons:

- **In a team it was in the way.** Only the user can approve, so every task of every Developer
  waited for a click, and any edit asked again.
- **The analysis was no boundary.** What a script starts, what a package manager downloads and
  what a path becomes at run time cannot be read from a command. A team's member already runs
  commands with its own permission, so refusing some spellings in this one place protected
  nothing, at the cost of a shell reader and lists of every file in a worktree.

## Decision

1. **The configuration is `.faifocode/worktree.yaml` on the base branch**, read with a bounded Git
   from a commit of a local or remote-tracking branch. The worktree's own copy never counts, so a
   change an agent makes there cannot choose the commands before review. The desktop records the
   base branch of a worktree it creates as `branch.<name>.faifocode-base` in the repository's own
   Git configuration, and so does the daemon for a team's task and for a branch a phone asked
   for; other worktrees use the default branch of `origin`, then the main checkout's branch. A
   team's own run reads the task's `base_commit`, also when the branch has moved on. The
   [guide](../worktree-setup.md) has the schema. The parser accepts the small part of YAML the
   schema needs and refuses the rest with a line number. There is no Settings page for commands.

2. **An approval is for a repository, a computer, a place and a content.** The repository is its
   common Git directory and when that was made; the place is this machine or the Runner labels;
   the content is the SHA-256 of the whole file. The daemon keeps it in its own database, never in
   the repository. Every worktree of the repository uses it, and editing code does not end it.
   Another content or place asks again. Withdrawing removes every content approved for that
   repository, computer and place, so that going back to an earlier file does not run unasked. An
   approval can therefore be withdrawn whatever the file is now: changed, missing or invalid.

3. **Only the local desktop approves and withdraws.** `session.setup.preview`, `start`, `status`,
   `stop` and `revoke` are refused to remote devices and have no agent tool. `start` carries the
   digest that was shown, and says explicitly that the user approves it when no approval is
   stored; another content is refused as `approval_changed` with the new preview. A job an agent
   starts cannot carry a setup's metadata.

4. **A team's task is set up by itself.** When a task's assignment is sent to its Developer in the
   worktree FaifoCode made for it, and the content at `base_commit` is approved for this machine,
   the daemon queues the setup as a managed job of the Developer's conversation. The assignment does
   not wait for the setup, only for the answer whether it was queued, and says that the job runs
   only then. That answer may need the file read again, after a restart for example. This is done
   off the event loop, and only later messages to the same member wait behind it. Without
   an approval the setup is left out, and the user is told once for each repository and content. A
   missing, invalid or unapproved file never holds up a worktree or an assignment.

5. **A changed worktree falls back to the member's permission.** The approval is for commands on
   what the base branch holds. When the job's turn comes and `HEAD` is still `base_commit` with no
   change Git reports, the approval is enough. Otherwise the commands would run the member's own
   unreviewed scripts, so the member's permission decides as for any command: `full` runs, `ask`
   asks in the conversation, `read-only` does not run. The job is not dropped for the change. The
   check runs off the event loop, at the last step before the process starts.

6. **One managed job runs the whole chain** ([ADR 0127](0127-daemon-background-tasks.md)): skip the
   setup steps that finished, set up, then build and test when a person chose them. It is a
   generated `/bin/sh` script, the same here and on a Runner, and stops at the first failure. Its
   marker lines carry a tag of that job, from which the daemon reads the current step out of the
   ordinary output. A person's run reports with `notify`. A team's run uses `resume_on_failure`: a
   failure wakes the Developer with the end of the log, a success starts no agent turn, and a stop,
   a withdrawal or a refused permission wakes nobody. The Developer runs the commands again with
   the tools and permission it has.

7. **One setup at a time on a machine**, across conversations, decided where the ledger gives out
   slots. It holds back only other setups. A Runner job takes no local slot, waits while no
   Runner is free, and never falls back to this machine.

8. **Finished setup steps count for the same machine or Runner, worktree, configuration content
   and content of `setup.files`, while every one of `setup.outputs` is there.** The record is one
   small file in the worktree's Git directory, or in the workspace a Runner keeps. It is written
   to a new file and moved into place, so a link is never written through. It names every output,
   also one that is not there yet, and ends with a digest of its own lines: a record that is cut
   short, changed or of another version counts for nothing. Build and test always run. **Run every
   setup step again** is for what this does not see.

9. **Paths of the configuration stay in the worktree.** `directory`, `files` and `outputs` are
   relative and cannot name `..` or `.git`. The machine that runs a step resolves its directory
   when the step starts, since an earlier step may have replaced it with a link, and an output
   counts only when it is really below the root.

10. **Removing a worktree ends its setup.** A waiting job is cancelled and a running one stopped
    before Git removes the folder.

## Consequences

- **Approved commands are not contained on this machine.** They run with the access of the user's
  account and can read and write what the account can. The approval screen and the guide say so.
  What limits them is that they were merged, that the user read them, and that a changed worktree
  needs the member's own permission. On macOS nothing this repository ships could enforce more:
  Seatbelt (`sandbox-exec`) is deprecated, and App Sandbox helpers, a virtual machine and Endpoint
  Security need entitlements or another package. On a Runner the managed job's containment applies.
- **The approval holds the commands, not the scripts they call.** `sh scripts/setup.sh` runs the
  version in the worktree: for a team's own run that is the merged one, or the member's permission
  decides. A person who opens the dialog runs the worktree as it is.
- Files Git ignores do not count as a change in point 5, so a setup command that reads one meets
  whatever the Developer left there.
- The daemon's database has the protection of the user's account and no more. An agent with full
  access to that account could write to it, as it could run the commands directly. The boundary is
  that no agent tool and no remote request can approve.
- Finished setup does not notice a change to a file that is not in `setup.files`, a changed tool, a
  package the network now answers differently, or what changed below an output.
- A daemon that restarts ends a waiting setup as interrupted, like every managed job that had not
  begun, and a team's Developer is woken with that. A daemon killed during a step leaves the step
  unfinished; trying again starts at it, so steps should be safe to repeat.
- A Runner approval covers only runs a person starts. A team's own run is always on this machine.
- Worktrees outside a team, and the checkouts of a Leader or of Planning, are set up only from the
  dialog. A conversation has no daemon session before its first message, so it cannot run a setup
  until then.
- A local setup is refused on Windows, before anything is approved. Managed jobs run there
  ([ADR](2026-12-22-windows-managed-process-jobs.md)), but `run` means `/bin/sh -e`, and the script
  that keeps the order, the progress and the checks of folders and outputs is one too, while such a
  job takes a program or one line for `cmd.exe`. Supporting it needs its own decision: which shell
  `run` means there and where it comes from, how one file serves both kinds of machine, and that
  script again for it.
- Remote-machine windows do not offer the dialog yet.

The dialog's states, from the offline test with invented data, in both themes:
[choosing a place](../evidence/worktree-setup/1-choose-place-light.png),
[approving here](../evidence/worktree-setup/2-approve-here-light.png),
[a busy Runner pool](../evidence/worktree-setup/3-approve-runner-light.png),
[changed since approval](../evidence/worktree-setup/4-changed-light.png),
[a failed run](../evidence/worktree-setup/5-failed-light.png),
[running](../evidence/worktree-setup/6-running-light.png),
[no configuration](../evidence/worktree-setup/7-no-configuration-light.png),
[an invalid one](../evidence/worktree-setup/8-invalid-configuration-light.png),
[another branch to choose](../evidence/worktree-setup/9-another-branch-light.png),
[only a build](../evidence/worktree-setup/10-only-a-build-light.png),
[already approved](../evidence/worktree-setup/11-approved-light.png) and
[an approval to withdraw without a configuration](../evidence/worktree-setup/12-earlier-approval-config-missing-light.png).

## Alternatives

- **Approve each worktree, with a digest of its files.** The first version; see Context.
- **Run setup without any approval, since the file was merged.** Rejected: a repository somebody
  just cloned has merged files too, and nobody on this computer read them.
- **Drop a team's setup when the worktree changed while it waited.** Rejected: a Developer begins at
  once, so with several tasks most setups would never run.
- **Make the Developer wait for the setup.** Rejected: reading and editing do not need it.
- **Commands in Settings.** Rejected: they would not be reviewed with the code they build.
- **Read the worktree's copy of the file.** Rejected: the change under review would choose what
  runs.
- **A job for each step.** Rejected: a Runner pool could give each to another machine, and the
  daemon would need a scheduler of dependent jobs.
