# A worktree is set up on request

Status: accepted
Date: 2026-12-22

## Context

A conversation owns its worktrees ([ADR 0111](0111-worktrees-belong-to-conversations.md)). Reading,
editing and reviewing need nothing but the files, while a build may need packages and generated
code. Running a repository's commands whenever a worktree is made would slow every worktree down
and run code nobody read. The daemon already runs managed jobs with durable state, output and
Stop ([ADR 0127](0127-daemon-background-tasks.md)) and sends a snapshot of a worktree to a paired
Runner.

## Decision

1. **Nothing runs by itself.** Creating a worktree does not read or run a configuration. A person
   opens Set up or test…, picks this machine or a Runner label, with neither preselected, and
   approves. There is no Settings page for commands.

2. **The configuration is `.faifocode/worktree.yaml` on the base branch**, read with a bounded
   git from a commit of a local or remote-tracking branch. The worktree's own copy does not
   count, so a change an agent makes there cannot replace the commands before review. The desktop
   records the base branch of a worktree it creates as `branch.<name>.faifocode-base` in the
   repository's own Git configuration, and so does the daemon for a team's task (the integration
   branch it started from) and for a branch a phone asked for; other worktrees use the default
   branch of `origin`, then the main checkout's branch. The [guide](../worktree-setup.md) has the
   schema. The parser accepts the small part of YAML the schema needs and refuses the rest with a
   line number.

3. **Approval is a digest of facts.** The daemon builds a plan and hashes the repository, the
   worktree and its identity (its git directory and that directory's birth time), the ref and the
   configuration's blob, every command and canonical directory, the content of every file Git does
   not ignore (the index, and each changed or untracked file or link as it is now; a changed
   submodule, a nested repository or more than 4096 uncommitted files refuse the plan), the content
   of listed files and of scripts the commands name, where every link on the way of a named path leads, the outputs, the
   time limit, this machine or the labels, and whether build and test are included.
   `session.setup.start` carries the digest that was shown. A different one is refused as
   `approval_changed` with the new plan. The facts are read again when a job leaves the queue:
   before a local process starts and before a spec goes to the Runner that took the job. A mismatch
   ends the job as `setup_changed`, never launched. The job's script checks the hashes once more
   before its first command, and a script again before its own step unless Git ignores it or it is
   below an output. Links are checked the same way. The machine that runs a step also resolves the
   folders the step changes to, runs scripts in or writes to when it starts, and refuses one outside
   the root: only that machine knows what an earlier step or run left there. A listed file that Git
   ignores counts for a Runner too, although the snapshot leaves it out.

   What a command names is read the way a shell splits it: quotes, `sh -c` text, `$PWD`, `$HOME`,
   redirections, and the folders `cd` or `-C` change to, command by command. Where the order is not
   plain, as in a loop, every order counts. Paths are resolved as the system does, link by link, so
   `..` after a linked folder is the parent of its target. A path that leads out of the worktree,
   directly or through a link, is refused when it is run, read or written. Only installed tools,
   `/dev`, and folders or missing paths that are mere arguments may be outside.

4. **Only the local desktop asks.** `session.setup.preview`, `start`, `status` and `stop` are
   refused to remote devices and have no agent tool. A task an agent starts cannot carry a
   setup's metadata. Read-only conversations cannot start one. The approval replaces the job's
   usual permission request, since it is for the same command, and grants nothing else.

5. **One managed job runs the whole chain**: check the files, skip setup steps that finished,
   set up, then build and test. It is a generated `/bin/sh` script, so it is the same here and on
   a Runner, and it stops at the first failure. Its marker lines carry a tag of that job, from
   which the daemon reads the current step out of the job's ordinary output. A setup reports with
   `on_completion: notify`: a person asked for it, and no agent turn starts.

6. **Finished setup steps are evidence for one place.** The script records the number of finished
   steps under a key of the setup's commands, files, outputs and worktree identity, the commit and
   the content of every file Git does not ignore, without what is below an output. With it go the
   machine, the outputs that were there, and a digest of every path the finished steps' commands
   can name.

   A step can also read a file that no command names and Git ignores. So beside the record is a
   list of every other file below the root, outputs left out: inode, size, change time to the
   nanosecond and path. The change time is used since a program cannot set it back. The list is
   taken after a step and compared before finished steps are skipped. At the end of a run, files
   that later steps added join it; when a later step changed or removed a file that setup left, the
   list stays as it was, no longer fits, and setup runs again. What cannot be listed, or a link that
   leads out of the root, never counts: without evidence setup runs again. Hashing every ignored
   file was rejected, since build output can be many gigabytes.

   The record and the list are each drafted in a new
   file with an unpredictable name and moved into place, so a link in a snapshot is never written
   through. Here they are in the worktree's git directory, which goes with the worktree; on a
   Runner they are in the workspace that Runner keeps for the worktree. Another key, machine, digest
   or list, or a missing output starts over, and an output counts only when it is really below
   the root. Build and test are never skipped.

   A Runner's workspace also keeps files of earlier runs that no snapshot replaces. The script
   compares those the commands can name with what the record says finished setup left; it starts
   over when one of them changed, and removes the rest before its first command. So one
   approval does not run whatever version of an unseen script a workspace happens to hold. Refusing
   such commands instead was rejected, since a build's own test program is one.

   Links of earlier runs come first. At every place on the way of a named path where the snapshot
   has no link, one in the workspace is removed unless finished setup left it leading to the same
   place below the root. Only then are files removed, each from the folder its name says. So a
   leftover link neither sends a command elsewhere nor makes the clearing delete a file that the
   snapshot brought.

7. **One setup at a time on a machine**, across conversations, decided where the ledger gives out
   slots. It holds back only other setups. A Runner job takes no local slot, waits while no
   Runner is free, and never falls back to this machine or to a team's slots.

## Consequences

- Failure, cancellation and output are those of any managed job, listed under the conversation
  that started it. Nothing new decides what needs attention.
- Reading the commands is not a boundary. The digest holds every file Git does not ignore, so
  what a script imports is approved with it; among ignored files it follows only the listed files
  and the scripts a command names. A folder, a written path, a script or a program that a variable,
  a pattern or another command decides refuses the plan, and so does a name in the worktree that a
  link takes out of it. The job's script resolves a path that is not there yet through the nearest
  place on its way that is.
  Approved commands have the access of the account that runs them; on this machine this is not a
  sandbox. On macOS nothing this repository ships can enforce it: Seatbelt (`sandbox-exec`) is
  deprecated, and App Sandbox helpers, a virtual machine and Endpoint Security need entitlements or
  another package, as [ADR 0127](0127-daemon-background-tasks.md) found for managed jobs. Whether
  to take one of those up is a product decision left open. An enforced local setup would also stop
  setups that write to caches such as `~/.npm` unless those are listed.
- Any change to the worktree outside the outputs both asks for approval again and discards finished
  setup. That sets up more often than some repositories need, and never skips setup on files it was
  not run on. Declaring outputs is how a repository narrows it.
- Finished setup says nothing about what is outside the worktree: installed tools, caches in the
  home folder, the environment and the network. Nor does it see an ignored file that somebody edits
  while setup runs, or what changed below an output. Run every setup step again is for those.
- Trying a job again names that job, and the daemon uses the worktree recorded with it. Only the
  conversation that started it may, and only while the same worktree exists.
- A conversation has no daemon session before its first message, so it cannot run a setup until
  then. The dialog says so.
- A daemon killed during a step leaves that step unfinished; trying again starts at it, so steps
  should be safe to repeat.
- Windows has no managed local processes, so a local setup is refused there.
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
[another branch to choose](../evidence/worktree-setup/9-another-branch-light.png) and
[only a build](../evidence/worktree-setup/10-only-a-build-light.png).

## Alternatives

- **Run setup when a worktree is created.** Rejected: it delays work that needs no setup and runs
  unread commands.
- **Commands in Settings.** Rejected: they would not be reviewed with the code they build.
- **Read the worktree's copy of the file.** Rejected: the change under review would choose what
  runs. Its scripts are still its own, which is why their content is part of the approval.
- **A job for each step.** Rejected: a Runner pool could give each to another machine, and the
  daemon would need a scheduler of dependent jobs.
